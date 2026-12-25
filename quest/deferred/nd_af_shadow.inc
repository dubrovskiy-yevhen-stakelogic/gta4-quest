// The mono shared sun-shadow scope (the 1280^2 D32S8 atlas `d0`) in the A-full LIVE run path, and the O-SH
// oracle. Part of quest/deferred (included by graphics_system.cpp inside rex::graphics::gta4_native after
// nd_af_head.inc); the std-only decisions are nd_af_shadow_plan.h (host test tests/nd_af_shadow_tests.cpp).
// Everything is off by default: gta4_quest_nd_sh bit 8 clear and gta4_quest_sh_oracle 0 = today's stream
// (NdAfRunClass = NdClassifyDraw + one bool, the record-loop hooks test nd_sh_frame_).
//
// ADMISSION (NdAfShFrame, once per frame from RecordNativeFrame after the shadow policy; NdAfRunClass per
// draw from the feed and the look-ahead). The frame admits the shadow scope when bit 8 is set, the frame
// redraws the map (not skip_shadows / shadows_off: adaptive policy, night), gta4_native_shadow_min_indices is
// 0 (its record-loop `continue` would drop a member the head issue already drew), not a diagnostic frame, the
// live path is on (nd_af_live_frame_: gta4_quest_nd_runs 2, no probe / oracle frame), not an O-G sample frame,
// and gta4_quest_nd_runs_lean has the head issue and both lite bits (64 | 128 | 256: the CPU gate below). A
// draw is then a SHADOW-class run member when it is not G-buffer (NdClassifyDraw first, unchanged) and
// NdShClassK holds: the atlas target (the recorder's shadow_map_targets on the draw's own
// state: colour 0 of zero width, a square depth >= 512; no colour attachment, a depth-stencil with
// stencil), NO pixel shader (shadowzdir_vs0 / vs1; the 4-6 % alpha cut-out draws stay old path), depth
// GEQUAL / GREATER with write, stencil KEEP (or write mask 0) on every side the cull mode keeps -- i.e.
// the EQUAL KEEP occluders; the cascade quads (ALWAYS REPLACE) are not admitted and end the run, so a run
// never spans a stencil group. The feed (nd_af_block.inc) and the look-ahead (nd_af_runs.inc) never put
// two classes in one run (PredRun::shadow, NdAfBlockState::run_cls).
//
// RUN KEY. Unchanged A-full X (nd_masks.inc NdRunLinkFail): the same target (atlas handle / format) and
// core = VS, PS (none), declaration, strides, primitive and EVERY fixed-function field but the stencil
// references (NdFixedHashWithoutRefs: depth enable / function / write, stencil enable, two-sided, front and
// CCW fail / zfail / pass / function, compare and write masks of both faces, cull mode, polygon mode, depth
// bias enable / representable, slope and constant bias bits, depth clamp, clip planes, viewport,
// scissor), the masks, V_ps, shared rest, descriptor page. The stencil REFERENCE (per face) is per member:
// NdAfLiveSegments starts a segment where it changes and the issue sets it per segment (with the compare
// and write masks). Hence a merged draw has one depth / stencil / cull / bias state and per-segment refs:
// exactly the state each member's own draw had (4.1 is not even needed: title order is kept).
//
// FAMILIES (nd_af_member.inc NdAfFamilyOf): a family without PS whose VS name contains "shadow" carries
// gta4_quest_nd_runs_family bit 3 (kNdAfFamilyShadow) only; a shadow run takes only such families (the
// bit is implied by gta4_quest_nd_sh bit 8; under the default family mask 7 they never run in the
// G-buffer). Member pipeline = member VS + the stock depth-only fragment stage (none / the empty one),
// the same depth-stencil state; the prover refusing vs1 (bones) keeps it on the old path (counted).
// (SH3 fix) shadowzdir_vs0 / vs1 read their cascade / bone matrix as c[C + min(a0, T - 1)], a0 from
// FClamp(-256, 255): the analyzer bounds that read from c0 (dyn_m0), which the family proxy refuses -- no
// family bit 2, link=family on every pair, no run ever. With bit 8, nd_masks.inc g_nd_afx_dyn_m0 (NdAfShLatch)
// makes a VS-only dyn_m0 draw A-full X, and the member VS redirects every such load to the record for an index
// < 12 (nd_spirv_member.h redirect_dynamic_m0).
//
// COMPACT ("position-only", C2) BLOCKS (NdAfShSpan, nd_af_shadow_plan.h NdShSpanOf): a shadow member's
// block keeps only the 4-byte hull [off, off + span) of the bytes its pipeline's attributes read on the
// member stream (shadowzdir reads the position: 12-16 of 32-64 B). The feed (NdAfBlockNoteSources) builds
// it from source stride `stride` (NdAfGpuJob::src_stride_words, nd_af_block.comp) and tags the member key
// with the span (NdShSpanKeyTag; the head proof mixes the same tag); the member / store pipelines of a
// shadow family read it with binding stride `span` and attribute offsets - off (NdAfShPipelineSpan,
// cross-checked against the feed's span of the same state: no pipeline on a mismatch); the accept and the
// head proof check the block stride against the expected one (NdAfShStrideOk / the run's). Exact: every
// attribute fetch reads the same bytes. The block check (gta4_quest_nd_block_check) skips compact blocks
// (its CPU reference copies whole vertices); O-SH is their proof.
// BUDGET (NdAfShBudgetLeft, NdShBudget): shadow runs share the block cache but build at most
// gta4_quest_sh_block_build_mb (0 = 2 MiB) a frame out of the global budget, and nothing new while
// shadow-resident bytes (NdAfBlockCache::sh_bytes) reach gta4_quest_sh_block_cache_mb (0 = 24 MiB); the
// rest of the run's members go the old path. The sim (NdAfSim) knows no shadow budget: off for the session
// once a shadow run is planned.
//
// MONO SCOPE. The atlas scope is shared (stereo_tape.cpp scope_eye = eye_any && !shared_any): recorded once,
// never taped; no right-eye replay, no O-C1a map, no NonUniform (no PS). Audit of nd_af_*: the issue / head
// issue bind only the member pipeline, the nd set (window, PS ring offset, shared offset), the block VB / ID /
// IB, per-segment stencil and the last member's push constants; NoteSampledViews of a member is the empty list
// of a depth-only draw; NoteDrawShader needs a PS (none); no eye counter, NdTwinView or RightSubmit is reached
// on the live path (only the O-G / O-VS oracles use them; O-VS is off for shadow runs, Run::shadow).
//
// CPU GATE (recorder <= old). A shadow run opens only with the head issue (lean bit 64: proven members are
// drawn at the head and never recorded -- no record-loop iteration, no BindCommonDrawState, no upload, no
// shared key) and the lite bits 128 / 256 (worker lite, memoised recorder facts and L_sh from the look-ahead's
// facts cache): the lesson (+0.8 ms recorder without lite). What the shadow scope adds on the recorder: the
// feed's facts per admitted draw (bit 2 cache, shared with the look-ahead), one look-ahead per run head, the
// head proof per member (pipeline lookup, key, L_sh from the facts cache); what it removes: the whole
// record-loop iteration of every proven member (~4-8 us). Measured by af_run.sh step shfps (gta4_quest_nd_sh 0
// vs 8, rec_cpu_ms of the af-cpu line and the quest_cpu buckets): the gate for any default-on is median(rec 8)
// - median(rec 0) <= 0 over >= 5 interleaved rounds.
//
// O-SH (gta4_quest_sh_oracle N: every N-th shadow REDRAW frame; _alt 0 identity, 2 SH3 live; _neg 1 k shifted
// / 2 last member of each segment dropped, path A only). Sample frame (recorder):
//   S  the first draw into the atlas (NdShCheck / nd_af_shadow_plan.h NdShStep): the caller ends the open
//      scope (the window's leading clear -- a pending T4 clear scope included -- is applied by that end),
//      NdShS copies the whole real atlas (depth + stencil) into the twin T_B (D32S8 1280^2, not an eye
//      image: never taped);
//   block every draw into the same atlas surface as the visible path records it (entries with their merged
//      count, NdShAfterDraw; head-issued members skipped at the loop top are entries too, NdShNoteSkipped);
//      on alt 2 path A is the live path (merged shadow runs into the real atlas; neg applies here);
//   V  the first other command (the 0->13 resolve): the caller ends the scope (an open run is issued
//      first), NdShV records every entry again through the renderer's Record* with the per-draw ND hooks
//      and the live path suspended (NdDrSuspendHooks: B = the old path, the R11 state cache reset before
//      and after) into one LOAD / STORE scope on T_B, copies the real atlas into T_A (the oracle needs only
//      TRANSFER_SRC of the game surface), and compares T_A with T_B in one dispatch of nd_og_compare.comp
//      (mask depth | stencil: depth as 32-bit words, stencil as the 8-bit value, every pixel of 1280^2).
//   result NdShOnSlotCompleted after the slot fence.
// Why a zero is evidence: the same input (B starts from the atlas A started from, after the clear), the
// same commands in the same order with the same states (B = what A's old path would record), so equal
// 1 638 400 depth words and stencil bytes say the visible atlas is bit for bit the old path's. Skips
// (nd_af_shadow_plan.h NdShSkipReason): no-draws, replay-failed, in-b (B issued a live member: blind),
// live-in-identity (alt 0 with a live member in A: harness), vacuous (alt 2 without a live shadow member
// in the block); diag, objects, scratch, twin-is-eye, compare-objects; a frame whose block never opened
// (no-block) or never closed (open-block). The visible frame of a sample is not measured (B doubles the
// pass); alt 0 samples do not admit the shadow scope on that frame (A = old path).
//
// Logcat GTA4ND:
//   af-sh frames=<n> admit=<frames> redraw=<frames> no_admit=<why:n,..> draws_pf=<atlas draws per admitted
//     frame> why=<ok:n,ps:n,depth:n,stencil_f:n,stencil_b:n,target:n,cull:n> runs_pf= members_pf=
//     segments_pf= issue=<at:n,..> built_kb_pf= plan_members= plan_old= budget0= sh_mb= cache_mb=
//     open_refused= neg_segs= fam=<afx_ok|dyn_m0|..:n> link=<NdLinkFail:n> stop=<kNdAfStop|link_<why>:n>
//     pred=<shadow heads predicted n >= 2> open=<none|kNdAfCut*:n> afx_gate=<0|1>
//     | o-sh samples= pass= diff= invalid= skips=                                        every 300 frames
//   (SH3 fix, fam= is the A-full X family of every admitted atlas draw, link= why the feed's shadow run ended,
//   stop= / pred= the look-ahead at shadow heads, open= the live open; with every atlas draw dyn_m0 there is
//   no family bit 2 -> link=family on every pair -> plan_members=0.)
//   sh-oracle n=<sample> f=<frame> alt=<0|2> neg=<0..2> draws=<block draws> entries=<recorded heads>
//     merged=<live members in the block> segments=<their segments> negsegs=<segments the control changed>
//     groups=<stencil-writing entries> diff_depth= diff_stencil= first=<depth:x,y;stencil:x,y|-> bbox=
//     px=<compared> max_ulp=- <PASS|DIFF|INVALID>
//   sh-oracle-skip f=<frame> alt= reason=<..>

#include "deferred/nd_af_shadow_plan.h"

// gta4_quest_nd_sh is shared with the SH1 tail (quest/deferred/nd_sh_tail.inc): whichever file comes first
// defines it (the other one sees the guard).
#ifndef GTA4_QUEST_ND_SH_CVAR_DEFINED
#define GTA4_QUEST_ND_SH_CVAR_DEFINED 1
REXCVAR_DEFINE_UINT32(gta4_quest_nd_sh, 11, "GTA IV/Graphics/Native Renderer",
                      "SH rewrite of the sun shadow pass, bits (0 = "
                      "today's stream): 1 / 2 / 4 the SH1 tail (quest/deferred/nd_sh_tail.inc), 8 SH3: the "
                      "shadow scope's occluders (shadowzdir, no PS) in the A-full live runs with compact "
                      "blocks and the head issue (needs gta4_quest_nd_runs 2 and gta4_quest_nd_runs_lean "
                      "64 | 128 | 256; quest/deferred/nd_af_shadow.inc)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
#endif
REXCVAR_DEFINE_UINT32(gta4_quest_sh_block_cache_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "SH3: no new shadow block while shadow-resident blocks reach this many MiB of the "
                      "shared A-full block cache (0 = 24)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_block_build_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "SH3: shadow block bytes built per frame in MiB, out of the global "
                      "gta4_quest_nd_block_build_mb budget (0 = 2)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "O-SH: every N-th shadow redraw frame the atlas window is recorded twice (the "
                      "visible path into the real atlas, the old path into a scratch twin) and depth + "
                      "stencil of the whole 1280^2 atlas compared bit for bit; logcat GTA4ND sh-oracle. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_oracle_alt, 0, "GTA IV/Graphics/Native Renderer",
                      "O-SH path A: 0 identity control (A and B the old path; must PASS), 2 SH3 live "
                      "(A = the merged shadow runs, gta4_quest_nd_sh bit 8), 3 O-C1 (C1, gta4_quest_cull_sh "
                      "2 / 3: A = the old path without the vkCmdDraw* of every marked draw; must PASS, c1_marked > 0), "
                      "1 / 4 / 5 = 2 (every SH stage on by default; SH3 is the only one with a live path here)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "O-SH NEGATIVE CONTROLS (must DIFF; only path A of a sample frame's block, whose "
                      "frame is not measured): 1 = k shifted one slot (firstInstance - 1 / + 1), 2 = the last "
                      "member of every merged segment of 2+ members not drawn. 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(uint32_t, gta4_quest_cull_sh_neg);  // C1 (quest/deferred/nd_c1_live.inc): O-C1's c1_neg

namespace {
constexpr uint32_t kNdShLogFrames = 300;
constexpr uint32_t kNdShResultBytes = 4096;
constexpr uint32_t kNdShSamplers = 10;  // nd_og_compare.comp: 3 + 3 + 1 + 1 + 1 + 1
// Why a frame did not admit the shadow scope (af-sh no_admit=).
enum : uint8_t {
  kNdShFrameOff,       // bit 8 clear
  kNdShFrameHeld,      // no redraw this frame (adaptive skip / shadow_interval)
  kNdShFrameNight,     // shadows_off (night / shadow_interval 0)
  kNdShFrameMinIdx,    // gta4_native_shadow_min_indices != 0
  kNdShFrameDiag,      // a diagnostic frame
  kNdShFrameLive,      // the live path is off this frame (nd_runs < 2, a probe / oracle frame, no blocks)
  kNdShFrameLean,      // gta4_quest_nd_runs_lean lacks 64 | 128 | 256 (the CPU gate)
  kNdShFrameOg,        // an O-G sample frame
  kNdShFrameIdentity,  // an O-SH identity (alt 0) sample frame: A = the old path
  kNdShFrameWhyCount
};
constexpr const char* kNdShFrameWhyNames[kNdShFrameWhyCount] = {"off",  "held", "night", "minidx", "diag",
                                                                "live", "lean", "og",    "identity"};
}  // namespace

struct Gta4NativeGraphicsSystem::NdAfShState {
  // Compact spans by (VS hash, declaration content hash, stride, stream): computed once (recorder thread).
  struct Span {
    bool compact = false;
    uint32_t off = 0, span = 0;
  };
  std::unordered_map<uint64_t, Span> spans;
  uint64_t frame_built = 0;  // shadow block bytes built this frame
  uint64_t live_members = 0;  // session: shadow members drawn by live merged runs (O-SH coverage)
  uint64_t latch_count = 0;
  // Log window.
  uint64_t frames = 0, admit_frames = 0, redraw_frames = 0, draws = 0, runs = 0, members = 0, segments = 0;
  uint64_t built_bytes = 0, plan_members = 0, plan_old = 0, budget_zero = 0, open_refused = 0, neg_segments = 0;
  std::array<uint64_t, kNdShFrameWhyCount> no_admit{};
  std::array<uint64_t, kNdShWhyCount> why{};
  std::array<uint64_t, kNdAfIssueCount> issue{};
  // (SH3 fix) af-sh fam= / link= / stop= / pred= / open= (NdAfShNoteDiag).
  std::array<uint64_t, size_t(kNdRefuseCount) + size_t(kNdAfxCount)> fam{};
  std::array<uint64_t, kNdLinkCount> link{};
  std::array<uint64_t, size_t(kNdAfStopCount) + size_t(kNdLinkCount)> stop{};
  std::array<uint64_t, kNdAfCutCount_> open{};
  uint64_t pred = 0;
  bool logged_on = false;

  // O-SH.
  struct Entry {
    size_t index = 0;
    uint32_t count = 0;
    bool recorded = false;
    NativeRenderingTarget target{};
  };
  struct Oracle {
    bool failed = false;  // scratch / compare objects could not be created: no more samples
    uint64_t counter = 0, samples = 0, pass = 0, diff = 0, invalid = 0;
    std::map<std::string, uint64_t> skips;  // log window
    NdShPhase phase = NdShPhase::kIdle;
    uint32_t alt = 0, neg = 0;
    NativeSurfaceImage* real_ds = nullptr;
    std::vector<Entry> entries;
    size_t pending_index = SIZE_MAX;  // the draw NdShCheck admitted, waiting for NdShAfterDraw
    NativeRenderingTarget pending_target{};
    uint64_t live_at_s = 0, segments_at_s = 0, neg_at_s = 0;
    uint64_t segments_total = 0, neg_total = 0;  // session: shadow live segments / control segments
    // Twins (D32S8 1280^2 at the atlas size), compare objects, result buffer.
    nd_dr::Image ta, tb;
    bool compare_tried = false, compare_ok = false;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    NativeUploadBuffer result{};
    bool result_coherent = true;
    // Pending readback (one sample in flight).
    bool pending = false;
    uint32_t pending_slot = 0, pending_frame = 0;
    uint64_t pending_latch = 0;
    uint32_t px_expected = 0;
    uint32_t draws = 0, heads = 0, groups = 0;
    uint64_t merged = 0, merged_segments = 0, negsegs = 0;
    // O-C1 (alt 3, quest/deferred/nd_c1_live.inc NdC1OshBeforeDraw): this sample's marked draws path A recorded
    // without vkCmdDraw*, of them marked by a negative control (c1_neg = gta4_quest_cull_sh_neg at S).
    uint32_t c1_neg = 0;
    uint64_t c1_marked = 0, c1_neg_inner = 0, c1_neg_cross = 0, c1_neg_other = 0;
  } o;
};

// ------------------------------------------------------------------------------------- frame --
// NdAfRunsLatch (every frame, before any draw): nothing is admitted until NdAfShFrame says so.
void Gta4NativeGraphicsSystem::NdAfShLatch() {
  nd_af_sh_admit_ = false;
  nd_sh_frame_ = false;
  // (SH3 fix) shadowzdir_vs0 / vs1 are dyn_m0 (their cascade / bone matrix read c[C + min(a0, T - 1)]
  // can reach c0..c11 by the analyzer's bound): no A-full X family before this gate, so every atlas draw
  // was its own one-member run (plan_members=0). Bit 8 opens NdFactsOf's A-full X for them (nd_masks.inc
  // g_nd_afx_dyn_m0; the member VS redirects those reads, nd_spirv_member.h).
  g_nd_afx_dyn_m0.store((REXCVAR_GET(gta4_quest_nd_sh) & kNdShBitAfull) != 0, std::memory_order_relaxed);
  if (!nd_af_sh_) [[likely]] return;
  ++nd_af_sh_->latch_count;
  nd_af_sh_->frame_built = 0;
}

// RecordNativeFrame, after the shadow policy (skip_shadows / shadows_off) and before the record loop.
void Gta4NativeGraphicsSystem::NdAfShFrame(bool skip_shadows, bool shadows_off, uint32_t shadow_min_indices,
                                          bool diagnostic_frame) {
  const uint32_t bits = REXCVAR_GET(gta4_quest_nd_sh);
  const uint32_t period = REXCVAR_GET(gta4_quest_sh_oracle);
  if (!(bits & kNdShBitAfull) && !period) [[likely]] return;  // (a pending O-SH result is still read)
  if (!nd_af_sh_) nd_af_sh_ = std::make_shared<NdAfShState>();
  NdAfShState& sh = *nd_af_sh_;
  NdAfShState::Oracle& o = sh.o;
  ++sh.frames;
  const bool redraw = !skip_shadows && !shadows_off;
  if (redraw) ++sh.redraw_frames;
  // A sample whose slot never completed (unsubmitted frame, device recovery) would hold `pending`
  // forever and stop the oracle silently: dropped after 8 latches (counted, logged).
  if (o.pending && sh.latch_count - o.pending_latch > 8) {
    o.pending = false;
    ++o.skips["lost"];
    NdLog(fmt::format("sh-oracle-skip f={} alt={} reason=lost", o.pending_frame, o.alt));
  }
  // O-SH: every period-th redraw frame that no other oracle / probe samples (one sample in flight).
  bool sample = false;
  if (period && redraw && !diagnostic_frame && !o.failed && !o.pending && !nd_og_frame_ && !nd_ov_frame_ &&
      !nd_la_oracle_frame_ && !nd_r3_oracle_frame_ && !IsNativeGpuProfileFrameActive()) {
    sample = ++o.counter % period == 0;
  }
  // (O-C1: 3 is its own path; 1 / 4 / 5 stay 2)
  const uint32_t alt_raw = std::min<uint32_t>(REXCVAR_GET(gta4_quest_sh_oracle_alt), 5);
  const uint32_t alt = alt_raw == 0 ? 0u : alt_raw == 3 ? 3u : 2u;
  uint8_t why = kNdShFrameWhyCount;
  // The bits this frame's live path actually runs with (latched in NdAfRunsLatch), not the cvar now: a
  // hot reload between the latch and here would admit a shadow scope whose runs then take the earlier
  // path (members recorded and accepted at their hooks: the CPU gate broken for that frame).
  const uint32_t lean = g_nd_af_lean;
  if (!(bits & kNdShBitAfull)) why = kNdShFrameOff;
  else if (shadows_off) why = kNdShFrameNight;
  else if (skip_shadows) why = kNdShFrameHeld;
  else if (shadow_min_indices) why = kNdShFrameMinIdx;
  else if (diagnostic_frame) why = kNdShFrameDiag;
  else if (!nd_af_live_frame_ || !nd_af_block_frame_ || !nd_af_runs_frame_ || !nd_frame_active_) why = kNdShFrameLive;
  else if ((lean & kNdAfShLeanNeeded) != kNdAfShLeanNeeded) why = kNdShFrameLean;
  else if (nd_og_frame_) why = kNdShFrameOg;
  else if (sample && (alt == 0 || alt == 3)) why = kNdShFrameIdentity;  // (O-C1: A is the old path too)
  if (why != kNdShFrameWhyCount) {
    ++sh.no_admit[why];
  } else {
    nd_af_sh_admit_ = true;
    ++sh.admit_frames;
  }
  if (!sh.logged_on && (bits & kNdShBitAfull)) {
    sh.logged_on = true;
    NdLog(fmt::format("af-sh on bits={:#x} lean={} runs={} (SH3: shadow scope in the A-full live runs)", bits, lean,
                      REXCVAR_GET(gta4_quest_nd_runs)));
  }
  if (!sample) return;
  if (alt == 2 && !nd_af_sh_admit_) return;  // a live sample needs the admitted scope (else vacuous)
  nd_sh_frame_ = true;
  nd_c1_osh_frame_ = alt == 3;  // O-C1: the record loop suppresses the marked draws of path A
  o.phase = NdShPhase::kArmed;
  o.alt = alt;
  o.neg = alt == 2 ? std::min<uint32_t>(REXCVAR_GET(gta4_quest_sh_oracle_neg), 2) : 0u;
  o.c1_neg = alt == 3 ? REXCVAR_GET(gta4_quest_cull_sh_neg) : 0u;
  o.real_ds = nullptr;
  o.entries.clear();
  o.pending_index = SIZE_MAX;
}

// NdAfRunsEndFrame.
void Gta4NativeGraphicsSystem::NdAfShEndFrame() {
  if (!nd_af_sh_) [[likely]] return;
  NdAfShState& sh = *nd_af_sh_;
  NdAfShState::Oracle& o = sh.o;
  if (nd_sh_frame_ && (o.phase == NdShPhase::kArmed || o.phase == NdShPhase::kInBlock)) {
    const char* reason = o.phase == NdShPhase::kArmed ? "no-block" : "open-block";
    ++o.skips[reason];
    NdLog(fmt::format("sh-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
  }
  o.phase = NdShPhase::kIdle;
  o.entries.clear();
  o.pending_index = SIZE_MAX;
  nd_sh_frame_ = false;
  nd_c1_osh_frame_ = false;
  nd_af_sh_admit_ = false;
  if (sh.frames < kNdShLogFrames) return;
  const double admit = sh.admit_frames ? double(sh.admit_frames) : 1.0;
  const auto list = [](const auto& counts, const auto& names) {
    std::string out;
    for (size_t i = 0; i < counts.size(); ++i)
      if (counts[i]) out += fmt::format("{}{}:{}", out.empty() ? "" : ",", names[i], counts[i]);
    return out.empty() ? std::string("-") : out;
  };
  std::string skips;
  for (const auto& [reason, n] : o.skips) skips += fmt::format("{}{}:{}", skips.empty() ? "" : ",", reason, n);
  const uint64_t cache_mb = nd_af_block_ ? nd_af_block_->cache.cache_bytes >> 20 : 0;
  const uint64_t sh_mb = nd_af_block_ ? nd_af_block_->cache.sh_bytes >> 20 : 0;
  // (SH3 fix) The diagnostics of a run that does not open: names of the coded reasons.
  std::array<const char*, size_t(kNdRefuseCount) + size_t(kNdAfxCount)> fam_names{};
  for (size_t i = 0; i < fam_names.size(); ++i)
    fam_names[i] = i < kNdRefuseCount ? kNdRefuseNames[i] : nullptr;
  static constexpr const char* kAfxNames[kNdAfxCount] = {"afx_ok", "afx_base", "afx_ps_dyn_vps", "afx_maxregs"};
  for (size_t i = 0; i < kNdAfxCount; ++i) fam_names[kNdRefuseCount + i] = kAfxNames[i];
  std::array<std::string, size_t(kNdAfStopCount) + size_t(kNdLinkCount)> stop_names{};
  for (size_t i = 0; i < stop_names.size(); ++i)
    stop_names[i] = i < kNdAfStopCount ? std::string(kNdAfStopNames[i])
                                       : std::string("link_") + kNdLinkFailNames[i - kNdAfStopCount];
  std::array<const char*, size_t(kNdAfStopCount) + size_t(kNdLinkCount)> stop_ptrs{};
  for (size_t i = 0; i < stop_ptrs.size(); ++i) stop_ptrs[i] = stop_names[i].c_str();
  NdLog(fmt::format(
      "af-sh frames={} admit={} redraw={} no_admit={} draws_pf={:.1f} why={} runs_pf={:.1f} members_pf={:.1f} "
      "segments_pf={:.1f} issue={} built_kb_pf={:.1f} plan_members={} plan_old={} budget0={} sh_mb={} cache_mb={} "
      "open_refused={} neg_segs={} fam={} link={} stop={} pred={} open={} afx_gate={:d} | o-sh samples={} pass={} "
      "diff={} invalid={} skips={}",
      sh.frames, sh.admit_frames, sh.redraw_frames, list(sh.no_admit, kNdShFrameWhyNames), double(sh.draws) / admit,
      list(sh.why, kNdShWhyNames), double(sh.runs) / admit, double(sh.members) / admit, double(sh.segments) / admit,
      list(sh.issue, kNdAfIssueNames), double(sh.built_bytes) / 1024.0 / admit, sh.plan_members, sh.plan_old,
      sh.budget_zero, sh_mb, cache_mb, sh.open_refused, sh.neg_segments, list(sh.fam, fam_names),
      list(sh.link, kNdLinkFailNames), list(sh.stop, stop_ptrs), sh.pred, list(sh.open, kNdAfCutNames),
      g_nd_afx_dyn_m0.load(std::memory_order_relaxed), o.samples, o.pass, o.diff, o.invalid,
      skips.empty() ? "-" : skips));
  sh.frames = sh.admit_frames = sh.redraw_frames = sh.draws = sh.runs = sh.members = sh.segments = 0;
  sh.built_bytes = sh.plan_members = sh.plan_old = sh.budget_zero = sh.open_refused = sh.neg_segments = 0;
  sh.no_admit = {};
  sh.why = {};
  sh.issue = {};
  sh.fam = {};
  sh.link = {};
  sh.stop = {};
  sh.open = {};
  sh.pred = 0;
  o.skips.clear();
}

// ------------------------------------------------------------------------------- admission --
// The feed (count: the af-sh why= counters) and the look-ahead: the run class of a draw.
uint8_t Gta4NativeGraphicsSystem::NdAfRunClass(const NativeCommand& command, const NativeRenderingTarget& target,
                                               bool count) {
  const bool nd_gbuf = NdClassifyDraw(command, target) == kNdClassGbuf;
  // quest/ndp/ndp_live.inc NdpGClsCheck: the worker's target-set G class marks (an expansion, a G native's view)
  // checked against this answer in the feed, and the census's target-set G draws. Off (c = 0: no mark, no census): one
  // byte and one bool test.
  if (count && ((command.quest_ndp_flags & quest_ndp::kCmdGChk) || ndp_g_census_r_)) [[unlikely]]
    NdpGClsCheck(command, nd_gbuf);
  if (nd_gbuf) return kNdAfRunGbuf;
  // REFL (nd_af_refl.inc): a draw into a reflection capture of a frame that admits one (refl class or
  // none: a reflection target has a colour attachment, never the atlas).
  if (nd_af_rf_admit_ && target.is_reflection) [[unlikely]] return NdAfRfRunClass(command, target, count);
  if (!nd_af_sh_admit_) [[likely]] return kNdAfRunNone;
  // quest/ndp/ndp_sh.inc: path A of an O-CL sample on an S1 frame (the mirrored expansions behind a sampled mirror
  // carrier; their addresses, sorted: pooled commands are not contiguous) draws pure old-path singles, so it shares
  // no block, window or firstInstance arithmetic with B (the S1 segments). Off: one empty() test.
  if (!ndp_s1_a_.empty() && std::binary_search(ndp_s1_a_.begin(), ndp_s1_a_.end(), &command, std::less<>()))
      [[unlikely]]
    return kNdAfRunNone;
  // The SH0 measurement modes change how shadow draws are recorded on the old path: the P-S2
  // shadow-only index cap (gta4_quest_nd_sh_cap -> g_quest_debug_draw.index_cap, set per window
  // command by nd_sh_tail.inc before the feed / look-ahead see the draw) and E2 / E3 / E4 on shadow
  // draws (gta4_quest_nd_sh_probe 8). A member proven at the head is drawn whole (the proof reads the
  // command's own index count), so no shadow run while either is active.
  if (g_quest_debug_draw.index_cap || nd_sht_probe_scope_) [[unlikely]] return kNdAfRunNone;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) return kNdAfRunNone;
  const bool atlas = NdShAtlasTarget(
      state->render_targets[0].width, state->depth_stencil.handle, state->depth_stencil.width,
      state->depth_stencil.height, target.color_attachment_mask, target.depth_stencil_attachment_active,
      target.depth_surface && (target.depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT));
  if (!atlas) return kNdAfRunNone;
  const uint8_t why =
      NdShClassK(NdShStateOf(command.fixed_function_state), state->pixel_shader_resource != nullptr, true);
  if (count && nd_af_sh_) {
    ++nd_af_sh_->draws;
    ++nd_af_sh_->why[why];
  }
  return why == kNdShOk ? kNdAfRunShadow : kNdAfRunNone;
}

// NdAfShSpan's computation without its cache (pure, static: the record writer's worker cache and the
// record check call it too, so the check leaves the shadow state alone). off / span: NdShSpanOf's values
// (0 when an attribute has no size or no VS / declaration / stream).
bool Gta4NativeGraphicsSystem::NdAfShSpanCompute(const NativePipelineState& state, uint32_t stream, uint32_t& off,
                                                 uint32_t& span) {
  off = span = 0;
  const NativeShader* vs = state.vertex_shader_resource;
  if (!vs || !state.vertex_declaration_resource || stream >= kVertexStreamCount) return false;
  const uint32_t stride = state.vertex_streams[stream].stride;
  std::vector<uint32_t> offsets, sizes;
  for (const NativeVertexInput& input : vs->vertex_inputs) {
    const VertexElement* element = nullptr;
    for (const VertexElement& e : state.vertex_declaration_resource->elements) {
      if (ConvertVertexUsageToLocation(e.usage, e.usage_index) == input.location) {
        element = &e;
        break;
      }
    }
    if (!element || element->stream != stream) continue;  // another stream / the default binding
    const uint32_t size = NativeVertexFormatSize(GetCompatibleVertexFormat(element->type, input.numeric_type));
    if (!size) return false;
    offsets.push_back(element->offset);
    sizes.push_back(size);
  }
  const NdShSpan s = NdShSpanOf(offsets.data(), sizes.data(), offsets.size(), stride);
  off = s.off;
  span = s.span;
  return s.compact;
}

// The compact span of a draw state's member stream (true: compact; nd_af_shadow_plan.h NdShSpanOf over
// the attributes GetOrCreatePipeline builds: each VS input matched to a declaration element on `stream`,
// GetCompatibleVertexFormat's size). Cached per (VS, declaration, stride, stream).
bool Gta4NativeGraphicsSystem::NdAfShSpan(const NativePipelineState& state, uint32_t stream, uint32_t& off,
                                          uint32_t& span) {
  off = span = 0;
  const NativeShader* vs = state.vertex_shader_resource;
  if (!vs || !state.vertex_declaration_resource || stream >= kVertexStreamCount) return false;
  if (!nd_af_sh_) nd_af_sh_ = std::make_shared<NdAfShState>();
  NdAfShState& sh = *nd_af_sh_;
  const uint32_t stride = state.vertex_streams[stream].stride;
  const uint64_t key = NdMix(NdMix(NdMix(0x5A9, vs->hash), state.vertex_declaration_resource->content_hash),
                             uint64_t(stride) << 8 | stream);
  auto [it, inserted] = sh.spans.try_emplace(key);
  if (inserted) {
    uint32_t o = 0, sp = 0;
    const bool compact = NdAfShSpanCompute(state, stream, o, sp);
    it->second = {compact, o, sp};
    if (sh.spans.size() > 4096) {  // (never in practice: a few shadow VS / declarations)
      const NdAfShState::Span keep = it->second;
      sh.spans.clear();
      sh.spans.emplace(key, keep);
      it = sh.spans.find(key);
    }
  }
  off = it->second.off;
  span = it->second.span;
  return it->second.compact;
}

// The vertex stride a shadow member's block must have for the member pipeline: the compact span, else
// the whole vertex.
bool Gta4NativeGraphicsSystem::NdAfShStrideOk(const NativePipelineState& state, uint32_t stream,
                                              uint32_t block_stride) {
  uint32_t off = 0, span = 0;
  const bool compact = NdAfShSpan(state, stream, off, span);
  return stream < kVertexStreamCount && block_stride == (compact ? span : state.vertex_streams[stream].stride);
}

// NdAfMemberPipelineInfo (a shadow family's member / store variants): the member stream's binding reads the
// compact block. The span from the create info's own attributes must equal the feed's span of `state`;
// false = refuse the pipeline (mismatch).
bool Gta4NativeGraphicsSystem::NdAfShPipelineSpan(const NativePipelineState& state,
                                                  std::vector<VkVertexInputBindingDescription>& bindings,
                                                  std::vector<VkVertexInputAttributeDescription>& attributes) {
  VkVertexInputBindingDescription* binding = nullptr;
  uint32_t vertex_bindings = 0;
  for (auto& b : bindings) {
    if (b.inputRate != VK_VERTEX_INPUT_RATE_VERTEX || b.binding >= kVertexStreamCount) continue;
    binding = &b;
    ++vertex_bindings;
  }
  // Not one vertex stream: the feed never blocks such a member (NdAfBlockNoteSources `streams`: one
  // required stream). The pipeline's bindings and QuestRequiredVertexStreams are two
  // computations: should they ever disagree (a stream the feed compacts while the pipeline also binds
  // another), the pipeline would read a compact block at the whole stride -- refused instead.
  if (vertex_bindings != 1) {
    for (const auto& b : bindings) {
      if (b.inputRate != VK_VERTEX_INPUT_RATE_VERTEX || b.binding >= kVertexStreamCount) continue;
      uint32_t o = 0, sp = 0;
      if (NdAfShSpan(state, b.binding, o, sp)) return false;
    }
    return true;
  }
  const uint32_t stream = binding->binding;
  std::vector<uint32_t> offsets, sizes;
  for (const auto& a : attributes) {
    if (a.binding != stream) continue;
    offsets.push_back(a.offset);
    sizes.push_back(NativeVertexFormatSize(a.format));
  }
  const NdShSpan from_info = NdShSpanOf(offsets.data(), sizes.data(), offsets.size(), binding->stride);
  uint32_t off = 0, span = 0;
  const bool compact = NdAfShSpan(state, stream, off, span);
  if (from_info.compact != compact || (compact && (from_info.off != off || from_info.span != span))) return false;
  if (!compact) return true;
  binding->stride = span;
  for (auto& a : attributes)
    if (a.binding == stream) a.offset -= off;
  return true;
}

// NdAfBlockFlush: the block bytes a shadow run may build now (nd_af_shadow_plan.h NdShBudget).
uint64_t Gta4NativeGraphicsSystem::NdAfShBudgetLeft(uint64_t global_left) {
  if (!nd_af_sh_ || !nd_af_block_) return global_left;
  NdAfShState& sh = *nd_af_sh_;
  const uint32_t cache_mb = REXCVAR_GET(gta4_quest_sh_block_cache_mb);
  const uint32_t build_mb = REXCVAR_GET(gta4_quest_sh_block_build_mb);
  const uint64_t cap = uint64_t(cache_mb ? cache_mb : 24) << 20;
  const uint64_t frame = uint64_t(build_mb ? build_mb : 2) << 20;
  const uint64_t left = NdShBudget(global_left, frame - std::min(frame, sh.frame_built), nd_af_block_->cache.sh_bytes, cap);
  if (!left) ++sh.budget_zero;
  return left;
}

void Gta4NativeGraphicsSystem::NdAfShNoteBuilt(uint64_t bytes, uint32_t members, uint32_t old_members) {
  if (!nd_af_sh_) return;
  NdAfShState& sh = *nd_af_sh_;
  sh.frame_built += bytes;
  sh.built_bytes += bytes;
  sh.plan_members += members;
  sh.plan_old += old_members;
}

// NdAfLiveDraw, at a shadow run's head: the frame admitted the shadow scope (the lean bits of the CPU
// gate were checked there).
bool Gta4NativeGraphicsSystem::NdAfShOpenOk() {
  if (nd_af_sh_admit_) return true;
  if (nd_af_sh_) ++nd_af_sh_->open_refused;
  return false;
}

// NdAfLiveIssue (a shadow run of the visible path): the negative control of an O-SH sample's block.
uint32_t Gta4NativeGraphicsSystem::NdAfShNegLive() {
  if (!nd_sh_frame_ || !nd_af_sh_) [[likely]] return 0;
  const NdAfShState::Oracle& o = nd_af_sh_->o;
  return o.phase == NdShPhase::kInBlock ? o.neg : 0u;
}

void Gta4NativeGraphicsSystem::NdAfShNoteNegSegment() {
  if (!nd_af_sh_) return;
  ++nd_af_sh_->neg_segments;
  ++nd_af_sh_->o.neg_total;
}

// (SH3 fix) The coded diagnostics (nd_af_shadow_plan.h kNdShDiag*): feed facts / link, the
// look-ahead's stop at a shadow head, the live open. Recorder thread, admitted frames only.
void Gta4NativeGraphicsSystem::NdAfShNoteDiag(uint8_t kind, uint8_t why) {
  if (!nd_af_sh_) return;
  NdAfShState& sh = *nd_af_sh_;
  switch (kind) {
    case kNdShDiagFacts:
      if (why < sh.fam.size()) ++sh.fam[why];
      break;
    case kNdShDiagLink:
      if (why < sh.link.size()) ++sh.link[why];
      break;
    case kNdShDiagStop:
      if (why < sh.stop.size()) ++sh.stop[why];
      break;
    case kNdShDiagPred:
      ++sh.pred;
      break;
    case kNdShDiagOpen:
      if (why < sh.open.size()) ++sh.open[why];
      break;
    default:
      break;
  }
}

void Gta4NativeGraphicsSystem::NdAfShNoteIssue(uint8_t at, uint64_t members, uint32_t segments) {
  if (!nd_af_sh_) return;
  NdAfShState& sh = *nd_af_sh_;
  ++sh.runs;
  sh.members += members;
  sh.segments += segments;
  if (at < sh.issue.size()) ++sh.issue[at];
  sh.live_members += members;
  sh.o.segments_total += segments;
}

// --------------------------------------------------------------------------------------- O-SH --
// The record loop (nd_sh_frame_): at a draw (`target` = its target as recorded) or another command
// (`target` null; render phase markers included). 1 = S (seed before this draw), 2 = V (replay +
// compare before this command); the caller ends the open scope first.
uint32_t Gta4NativeGraphicsSystem::NdShCheck(const NativeCommand& command, const NativeRenderingTarget* target,
                                             size_t command_index, bool diag) {
  if (!nd_af_sh_) return 0;
  NdAfShState::Oracle& o = nd_af_sh_->o;
  const auto skip = [&](const char* reason) {
    o.phase = NdShPhase::kDone;
    o.entries.clear();
    o.pending_index = SIZE_MAX;
    ++o.skips[reason];
    NdLog(fmt::format("sh-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
    return 0u;
  };
  const bool draw = target != nullptr;
  bool atlas = false;
  if (draw) {
    const NativePipelineState* state = command.pipeline_state.get();
    atlas = state && target->depth_surface &&
            NdShAtlasTarget(state->render_targets[0].width, state->depth_stencil.handle, state->depth_stencil.width,
                            state->depth_stencil.height, target->color_attachment_mask,
                            target->depth_stencil_attachment_active,
                            (target->depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) &&
            target->samples == VK_SAMPLE_COUNT_1_BIT && target->depth_format == target->depth_surface->format;
  }
  const bool same = atlas && target->depth_surface == o.real_ds;
  const uint8_t step = NdShStep(o.phase, draw, atlas, same, command.type == CommandType::kRenderPhaseMarker);
  switch (step) {
    case kNdShStepS:
      if (diag) return skip("diag");
      o.real_ds = target->depth_surface;
      o.c1_marked = o.c1_neg_inner = o.c1_neg_cross = o.c1_neg_other = 0;
      o.entries.clear();
      o.pending_index = command_index;
      o.pending_target = *target;
      return 1;
    case kNdShStepMember:
      if (diag) return skip("diag");
      o.pending_index = command_index;
      o.pending_target = *target;
      return 0;
    case kNdShStepV:
      if (o.entries.empty()) return skip("no-draws");
      return 2;
    default:
      return 0;
  }
}

// What the visible path recorded for the draw NdShCheck admitted (the record loop's nd_after_draw).
void Gta4NativeGraphicsSystem::NdShAfterDraw(size_t command_index, size_t count, bool recorded) {
  if (!nd_af_sh_) return;
  NdAfShState::Oracle& o = nd_af_sh_->o;
  if (o.phase != NdShPhase::kInBlock || o.pending_index != command_index) return;
  o.pending_index = SIZE_MAX;
  NdAfShState::Entry& e = o.entries.emplace_back();
  e.index = command_index;
  e.count = uint32_t(count);
  e.recorded = recorded;
  e.target = o.pending_target;
}

// NdAfHeadSkip: a member the head issue drew is an entry of the open block (same target as the head's).
void Gta4NativeGraphicsSystem::NdShNoteSkipped(size_t index) {
  if (!nd_af_sh_) return;
  NdAfShState::Oracle& o = nd_af_sh_->o;
  if (o.phase != NdShPhase::kInBlock || o.entries.empty() || index >= current_frame_.size()) return;
  NdAfShState::Entry e = o.entries.back();
  e.index = index;
  e.count = 1;
  e.recorded = true;
  o.entries.push_back(std::move(e));
}

// Twins T_A / T_B in the atlas' format and size, the result buffer.
bool Gta4NativeGraphicsSystem::NdShEnsure() {
  NdAfShState::Oracle& o = nd_af_sh_->o;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const uint32_t w = o.real_ds->width, h = o.real_ds->height;
  const VkImageAspectFlags aspect = o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  const auto match = [&](const nd_dr::Image& t) {
    return t.image && t.width == w && t.height == h && t.format == o.real_ds->format && t.aspect == aspect;
  };
  if (!match(o.ta) || !match(o.tb)) {
    nd_dr::DestroyImage(vulkan_device, o.ta);
    nd_dr::DestroyImage(vulkan_device, o.tb);
    if (!nd_dr::CreateImage(vulkan_device, o.real_ds->format, aspect, w, h, o.ta) ||
        !nd_dr::CreateImage(vulkan_device, o.real_ds->format, aspect, w, h, o.tb)) {
      nd_dr::DestroyImage(vulkan_device, o.ta);
      nd_dr::DestroyImage(vulkan_device, o.tb);
      o.failed = true;
      NdLog("sh-oracle: scratch twin creation failed (oracle off)");
      return false;
    }
    NdLog(fmt::format("sh-oracle: scratch twins {}x{} format={} aspect={:#x}", w, h, uint32_t(o.real_ds->format),
                      uint32_t(aspect)));
  }
  if (!o.result.buffer) {
    if (!CreateNativeUploadBuffer(kNdShResultBytes, o.result, true)) {
      o.result = NativeUploadBuffer{};
      return false;
    }
    o.result_coherent = (vulkan_device->memory_types().host_coherent & (1u << o.result.memory_type)) != 0;
  }
  return true;
}

// The compare pipeline (nd_og_compare.comp, the O-G words; its own objects: one set).
bool Gta4NativeGraphicsSystem::NdShEnsureCompare() {
  NdAfShState::Oracle& o = nd_af_sh_->o;
  if (o.compare_tried) return o.compare_ok;
  o.compare_tried = true;
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("sh-oracle: compare objects refused: {} (oracle off)", why));
    o.failed = true;
    return false;
  };
#if !ND_OG_HAVE_COMPARE
  return refuse("nd_og_compare_comp_spv.h missing (run quest/tools/nd/build_og_shader.sh)");
#else
  if (!::quest_nd::kNdOgCompareSpvValid) return refuse("nd_og_compare_comp_spv.h placeholder");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  std::array<VkDescriptorSetLayoutBinding, 7> bindings{};
  const uint32_t counts[7] = {3, 3, 1, 1, 1, 1, 1};
  for (uint32_t b = 0; b < 7; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b == 6 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = counts[b];
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &o.set_layout) != VK_SUCCESS)
    return refuse("descriptor set layout");
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kNdShSamplers},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &o.pool) != VK_SUCCESS) return refuse("descriptor pool");
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = o.pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &o.set_layout;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &o.set) != VK_SUCCESS) return refuse("descriptor set");
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &o.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &o.pipeline_layout) != VK_SUCCESS)
    return refuse("pipeline layout");
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &o.sampler) != VK_SUCCESS) return refuse("sampler");
  const VkShaderModule module = ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kNdOgCompareSpv,
                                                                    sizeof(::quest_nd::kNdOgCompareSpv));
  if (!module) return refuse("shader module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = o.pipeline_layout;
  const VkResult result = QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &o.pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    o.pipeline = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  o.compare_ok = true;
  NdLog("sh-oracle: compare objects ready");
  return true;
#endif
}

// S (the caller ended the open scope: the window's leading clear is applied): the real atlas -> T_B.
void Gta4NativeGraphicsSystem::NdShS(VkCommandBuffer command_buffer) {
  NdAfShState& sh = *nd_af_sh_;
  NdAfShState::Oracle& o = sh.o;
  const auto skip = [&](const char* reason) {
    o.phase = NdShPhase::kDone;
    o.entries.clear();
    o.pending_index = SIZE_MAX;
    ++o.skips[reason];
    NdLog(fmt::format("sh-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
  };
  if (!o.real_ds || o.real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED || !o.real_ds->resource.image) return skip("objects");
  if (!NdShEnsure()) return skip("scratch");
#if REX_PLATFORM_ANDROID
  // The twins must not be eye images (the tape would replay their scope for the right eye).
  if (quest_stereo::NdTwinView(o.tb.view) || quest_stereo::NdTwinView(o.ta.view)) return skip("twin-is-eye");
#endif
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  NativeSurfaceImage& real = *o.real_ds;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, o.tb.aspect);
  nd_dr::Seed(dfn, command_buffer, real.resource.image, real.layout, sync.stages, sync.access, o.tb.aspect, o.tb);
  o.live_at_s = sh.live_members;
  o.segments_at_s = o.segments_total;
  o.neg_at_s = o.neg_total;
}

// V (the caller ended the scope; an open run was issued): B into T_B, the real atlas -> T_A, compare.
void Gta4NativeGraphicsSystem::NdShV(VkCommandBuffer command_buffer) {
  NdAfShState& sh = *nd_af_sh_;
  NdAfShState::Oracle& o = sh.o;
  const auto skip = [&](const std::string& reason) {
    o.entries.clear();
    o.pending_index = SIZE_MAX;
    ++o.skips[reason.substr(0, reason.find(' '))];
    NdLog(fmt::format("sh-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
  };
  if (o.entries.empty() || !o.real_ds || o.tb.layout != nd_dr::AttachmentLayout(o.tb)) return skip("no-s");
  if (!NdShEnsureCompare()) return skip("compare-objects");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const uint64_t merged = sh.live_members - o.live_at_s;
  const uint64_t merged_segments = o.segments_total - o.segments_at_s;
  const uint64_t negsegs = o.neg_total - o.neg_at_s;
  // --- B: every entry again, the old path, one scope on T_B ---
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  const uint64_t live_before_b = sh.live_members;
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = o.tb.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {o.tb.width, o.tb.height}};
  info.layerCount = 1;
  info.pDepthAttachment = (o.tb.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
  info.pStencilAttachment = (o.tb.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  uint32_t heads = 0, failed = 0, draws = 0, groups = 0;
  std::vector<const NativeCommand*> run;
  for (const NdAfShState::Entry& e : o.entries) {
    if (!e.recorded || !e.count || e.index >= current_frame_.size()) continue;
    NativeRenderingTarget t = e.target;
    t.depth_view = o.tb.view;
    const NativeCommand& head = Scr(e.index);
    const size_t end = std::min(current_frame_.size(), e.index + e.count);
    // A stencil-writing entry (a cascade quad): the groups of the block.
    if (head.fixed_function_state.stencil_enable &&
        (head.fixed_function_state.stencil_pass || head.fixed_function_state.stencil_fail ||
         head.fixed_function_state.stencil_depth_fail))
      ++groups;
    bool recorded = false;
    if (head.type == CommandType::kDrawIndexedPrimitive) {
      uint32_t indices = 0;
      for (size_t i = e.index; i < end; ++i) {
        DrawIndexedPrimitiveCommand d{};
        std::memcpy(&d, Scr(i).bytes.data(), std::min(sizeof(d), Scr(i).bytes.size()));
        indices += d.index_count;
      }
      if (e.count > 1) indexed_merge_count_override_ = indices;
      recorded = RecordIndexedPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
      indexed_merge_count_override_ = 0;
    } else if (head.type == CommandType::kDrawPrimitiveUp) {
      if (e.count > 1) {
        run.clear();
        for (size_t i = e.index; i < end; ++i) run.push_back(&Cmd(i));
        recorded = RecordPrimitiveUpBatch(command_buffer, run, t.width, t.height, t, recording_resources_);
      } else {
        recorded = RecordPrimitiveUp(command_buffer, head, t.width, t.height, t, recording_resources_);
      }
    } else if (head.type == CommandType::kDrawPrimitive) {
      recorded = RecordPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
    }
    ++heads;
    draws += e.count;
    if (!recorded) ++failed;
  }
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(hooks);
  const uint64_t live_in_b = sh.live_members - live_before_b;
  // (O-C1: alt 3 is an identity sample for the SH3 reasons; with no marked draw in A it proves nothing)
  if (const char* reason = NdShSkipReason(o.alt == 3 ? 0u : o.alt, heads, failed, merged, live_in_b))
    return skip(fmt::format("{} draws={} failed={} merged={} in_b={}", reason, draws, failed, merged, live_in_b));
  if (o.alt == 3 && !o.c1_marked) return skip(fmt::format("vacuous c1_marked=0 draws={}", draws));
  // --- T_A: the visible atlas ---
  NativeSurfaceImage& real = *o.real_ds;
  if (real.layout == VK_IMAGE_LAYOUT_UNDEFINED) return skip("objects");
  {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, o.ta.aspect);
    nd_dr::Seed(dfn, command_buffer, real.resource.image, real.layout, sync.stages, sync.access, o.ta.aspect, o.ta);
  }
  // --- compare T_A (ref) with T_B (alt): depth and stencil of every pixel ---
  const VkDevice device = vulkan_device->device();
  for (nd_dr::Image* t : {&o.ta, &o.tb}) {
    NdLaBarrier(dfn, command_buffer, t->image, t->aspect, t->layout, nd_dr::SampledLayout(t->aspect),
                nd_dr::AttachmentStages(*t), nd_dr::AttachmentAccess(*t), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    t->layout = nd_dr::SampledLayout(t->aspect);
  }
  // Bindings 0 / 1 (the colour classes, masked off) hold the depth views: every statically used
  // descriptor must be valid.
  const std::array<VkImageView, kNdShSamplers> views = {o.ta.depth_view, o.ta.depth_view, o.ta.depth_view,
                                                        o.tb.depth_view, o.tb.depth_view, o.tb.depth_view,
                                                        o.ta.depth_view, o.tb.depth_view, o.ta.stencil_view,
                                                        o.tb.stencil_view};
  std::array<VkDescriptorImageInfo, kNdShSamplers> images{};
  for (uint32_t i = 0; i < kNdShSamplers; ++i)
    images[i] = {o.sampler, views[i], VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
  VkDescriptorBufferInfo buffer{o.result.buffer, 0, 128};
  std::array<VkWriteDescriptorSet, 7> writes{};
  const uint32_t first[7] = {0, 3, 6, 7, 8, 9, 0};
  const uint32_t count[7] = {3, 3, 1, 1, 1, 1, 1};
  for (uint32_t b = 0; b < 7; ++b) {
    VkWriteDescriptorSet& w = writes[b];
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = o.set;
    w.dstBinding = b;
    w.descriptorCount = count[b];
    if (b == 6) {
      w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      w.pBufferInfo = &buffer;
    } else {
      w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      w.pImageInfo = &images[first[b]];
    }
  }
  dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  // The host zeroes the words first: a sample whose command buffer never executes (a frame dropped
  // between recording and submit) then reads px=0 -> INVALID, never the previous sample's PASS. (No GPU
  // work uses the buffer now: the previous sample was read after its fence.)
  if (o.result.mapping) {
    std::memset(o.result.mapping, 0, 128);
    if (!o.result_coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = o.result.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
  }
  // Result words (nd_og_compare.comp): 0..6 zero, 7..14 ~0, 15..31 zero (disjoint fills).
  dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, 0, 7 * 4, 0u);
  dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, 7 * 4, 8 * 4, 0xFFFFFFFFu);
  dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, 15 * 4, 128 - 15 * 4, 0u);
  VkMemoryBarrier fill{};
  fill.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fill.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                           &fill, 0, nullptr, 0, nullptr);
  const uint32_t mask = ((o.tb.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? 8u : 0u) |
                        ((o.tb.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? 16u : 0u);
  const uint32_t push[4] = {o.tb.width, o.tb.height, mask, 0};
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline);
  dfn.vkCmdPushConstants(command_buffer, o.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline_layout, 0, 1, &o.set, 0,
                              nullptr);
  dfn.vkCmdDispatch(command_buffer, (o.tb.width + 7) / 8, (o.tb.height + 7) / 8, 1);
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                           &host, 0, nullptr, 0, nullptr);
  // The compute pass ran in the frame's command buffer: the recorder binds everything again.
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  o.pending = true;
  o.pending_slot = active_frame_slot_;
  o.pending_frame = uint32_t(diagnostic_submitted_frame_);
  o.pending_latch = sh.latch_count;
  o.px_expected = o.tb.width * o.tb.height;
  o.draws = draws;
  o.heads = heads;
  o.groups = groups;
  o.merged = merged;
  o.merged_segments = merged_segments;
  o.negsegs = negsegs;
  o.entries.clear();
}

// NdOnSlotCompleted (nd_common.inc): the sample's result.
void Gta4NativeGraphicsSystem::NdShOnSlotCompleted(uint32_t slot) {
  if (!nd_af_sh_) [[likely]] return;
  NdAfShState& sh = *nd_af_sh_;
  NdAfShState::Oracle& o = sh.o;
  // (A completion of this slot before the next latch is the previous submission's.)
  if (!o.pending || slot != o.pending_slot || sh.latch_count == o.pending_latch || !o.result.mapping) return;
  o.pending = false;
  if (!o.result_coherent) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.result.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  uint32_t v[32];
  std::memcpy(v, o.result.mapping, sizeof(v));
  ++o.samples;
  const uint8_t verdict = NdShVerdictOf(v[6], o.px_expected, v[3], v[4]);
  if (verdict == kNdShPass) ++o.pass;
  else if (verdict == kNdShDiff) ++o.diff;
  else ++o.invalid;
  const auto xy = [](uint32_t key) {
    return key == 0xFFFFFFFFu ? std::string("-") : fmt::format("{},{}", key & 0xFFFFu, key >> 16);
  };
  std::string first;
  if (v[10] != 0xFFFFFFFFu) first += "depth:" + xy(v[10]);
  if (v[11] != 0xFFFFFFFFu) first += std::string(first.empty() ? "" : ";") + "stencil:" + xy(v[11]);
  const std::string bbox = v[5] ? fmt::format("{},{},{},{}", v[13], v[14], v[15], v[16]) : std::string("-");
  // (O-C1, alt 3 only: the marked draws path A did not draw, and of them the negative-control marks)
  const std::string c1 = o.alt == 3 ? fmt::format(" c1_marked={} c1_neg={} c1_neg_inner={} c1_neg_cross={} c1_neg_other={}",
                                                  o.c1_marked, o.c1_neg, o.c1_neg_inner, o.c1_neg_cross, o.c1_neg_other)
                                    : std::string();
  NdLog(fmt::format("sh-oracle n={} f={} alt={} neg={} draws={} entries={} merged={} segments={} negsegs={} groups={}{} "
                    "diff_depth={} diff_stencil={} first={} bbox={} px={} max_ulp=- {}",
                    o.samples, o.pending_frame, o.alt, o.neg, o.draws, o.heads, o.merged, o.merged_segments, o.negsegs,
                    o.groups, c1, v[3], v[4], first.empty() ? "-" : first, bbox, v[6], kNdShVerdictNames[verdict]));
}

// NdDestroyObjects (nd_common.inc).
void Gta4NativeGraphicsSystem::NdShRelease() {
  nd_sh_frame_ = false;
  nd_c1_osh_frame_ = false;
  nd_af_sh_admit_ = false;
  if (!nd_af_sh_) return;
  NdAfShState::Oracle& o = nd_af_sh_->o;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  nd_dr::DestroyImage(vulkan_device, o.ta);
  nd_dr::DestroyImage(vulkan_device, o.tb);
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (o.pipeline) dfn.vkDestroyPipeline(device, o.pipeline, nullptr);
    if (o.pipeline_layout) dfn.vkDestroyPipelineLayout(device, o.pipeline_layout, nullptr);
    if (o.sampler) dfn.vkDestroySampler(device, o.sampler, nullptr);
    if (o.pool) dfn.vkDestroyDescriptorPool(device, o.pool, nullptr);
    if (o.set_layout) dfn.vkDestroyDescriptorSetLayout(device, o.set_layout, nullptr);
  }
  if (o.result.buffer) DestroyNativeUploadBuffer(o.result);
  nd_af_sh_.reset();
}
