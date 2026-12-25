// REFL (design: the header of quest/deferred/nd_af_refl.inc): the reflection captures (water 320x180, environment
// 256x256: the K1 class `refl`, 353 draws a frame = 30 % of the recorded draws) in the A-full LIVE run path,
// and the O-RF oracle. Part of quest/deferred (included by graphics_system.cpp inside
// rex::graphics::gta4_native after nd_af_shadow.inc, whose SH3 admission it follows step by step); the
// std-only decisions are nd_af_refl_plan.h (host test tests/nd_af_refl_tests.cpp).
// Everything is off by default: gta4_quest_nd_refl 0 and gta4_quest_refl_oracle 0 = today's stream
// (NdAfRunClass tests one more bool, the record-loop hooks test nd_rf_frame_).
//
// MONO. The reflection images are not eye-size (stereo_tape.cpp EyeLocked: 2D, the eye extent, one layer),
// so a reflection capture is a SHARED scope: recorded once, never taped, no right-eye replay (as the sun
// atlas of SH3; the earlier version shared by the eyes). The live path reaches no eye counter, NdTwinView or
// RightSubmit there; the head issue calls NoteSampledViews / NoteDrawShader for its proven members as for G-buffer runs
// (a shared scope's taint / dead-consumption / flow bookkeeping, unchanged).
//
// ADMISSION (NdAfRfFrame once per frame from RecordNativeFrame next to NdAfShFrame; NdAfRunClass per draw
// from the feed and the look-ahead). A family (bit 1 water, bit 2 environment) is admitted on a frame when
// its bit is set and the record loop draws EVERY draw of its capture: its interval redraws it this frame
// (gta4_native_*_reflection_interval / the title's source-skip tag / A13 water on demand: not skip_*), it is
// not off (interval 0), and for water gta4_native_water_reflection_min_indices is 0 -- each of those is a
// record-loop `continue` AFTER the loop-top skip, which would drop a member the head issue already drew
// (SH3's shadow_min_indices lesson). The frame also needs (as SH3) a non-diagnostic frame, the live path
// (nd_af_live_frame_: gta4_quest_nd_runs 2, no probe / oracle frame), gta4_quest_nd_runs_lean 64 | 128 |
// 256 (head issue + both lite bits: the CPU gate), no O-G sample frame, no O-RF identity sample, and
// (override fix) Modern shaders off for the frame (no_admit=modern: else the PSs' forward-fog overrides
// may be selected, whose pipelines get no member pipeline).
// A draw is then a REFL-class run member (nd_af_refl_plan.h NdRfClassOf) when it is not G-buffer
// (NdClassifyDraw first, unchanged: reflection targets are never G-buffer) and draws into a reflection
// target of an admitted family, colour attachment 0 only, single-sample, not presenter / temporal, with a
// PS that is not a water surface, no light role. The feed (nd_af_block.inc) and the look-ahead
// (nd_af_runs.inc) never put two classes in one run (run_cls / PredRun::refl).
//
// RUN KEY. Unchanged A-full X (nd_masks.inc NdRunLinkFail): the same target (colour / depth handles and
// formats), core (VS, PS, declaration, strides, primitive and every fixed-function field but the stencil
// refs: blend, cull, depth, clip planes, viewport, scissor), masks, V_ps, shared rest (the water-reflection
// shared constants included), descriptor page. Title order is kept (one draw per segment run in primitive
// order: blending is exact). Whole-vertex blocks (no compact span: the PS reads the varyings).
//
// FAMILIES. A reflection run takes the families with a mask bit in gta4_quest_refl_family (default 6: 2
// every gta_default pair -- gta_default_vs0 / ps5, gta_default_vs8 / ps4 = 91 % of the class --, 4 the
// rest), never the shadow families (bit 3). The family build is the one of the G-buffer (nd_af_member.inc
// NdAfFamilyOf -> nd_af_member_spv.h -> nd_spirv_member*.h); a (VS, PS) pair is one family wherever it
// draws, its member pipeline is built per stock pipeline (target formats / blend of that pipeline).
// OVERRIDE FIX (fam=override on every class-R draw). The reflection PSs (gta_default_ps0/4/5/7/8,
// gta_cubemap_reflect_*, ...: 284 forward_fog/* entries of assets/shader_overrides) carry a native override candidate
// (NativeShader::override_entry), which the family proxy (nd_masks.inc NdFactsOf) and NdAfFamilyOf refused outright.
// Those candidates are ModernShaderFamily::kFog: selected only with gta4_modern_shaders on (default off) -- every
// pipeline of theirs uses the stock modules. Now a modern-only override (nd_masks.inc NdOverrideStockable) is A-full X
// (bit 2 only, refuse stays "override"
// for bits 0 / 1), its family is built from the stock words, NdAfMemberPipelineInfo requires the stock VS
// and a stock PS module for every member pipeline (with a PS record or without), and a frame with Modern
// shaders on admits nothing (no_admit=modern).
//
// BLOCKS / BUDGET (NdAfRfBudgetLeft, nd_af_refl_plan.h NdRfBudget): reflection runs share the block cache
// but build at most gta4_quest_refl_block_build_mb (0 = 1 MiB) a frame out of the global budget and nothing
// new while their resident blocks reach gta4_quest_refl_block_cache_mb (0 = 12 MiB; resident bytes recounted
// once a frame from the ids this file noted). The sim (NdAfSim) knows no reflection budget: off for the
// session once a reflection run is planned (as SH3).
//
// CPU GATE (as SH3). A reflection run opens only with the head issue and the lite bits; nothing proven at
// the head = the head is drawn alone (a one-member issue) and the members take the old path (the earlier path would
// record and accept every member: more recorder CPU than the old path).
//
// O-RF (gta4_quest_refl_oracle N: every N-th frame that redraws an admitted family; _alt 0 identity, 2
// live; _neg 1 k shifted / 2 last member of each segment dropped, path A only). With both families
// redrawn the samples alternate water / environment. Sample frame (recorder):
//   S  the first draw with depth into a reflection target of the sampled family (nd_af_refl_plan.h NdRfOracleTarget;
//      the window machine is SH3's NdShStep): the caller ends the open scope (the capture's leading clear
//      is applied), NdRfS copies the real colour (RGBA16F) into T_B colour and the real depth-stencil
//      (D32S8) into T_B depth;
//   block every draw into the same colour AND depth surfaces as the visible path records it (entries with
//      their merged count, NdRfAfterDraw; head-issued members skipped at the loop top are entries too,
//      NdRfNoteSkipped); on alt 2 path A is the live path (neg applies here);
//   V  the first other command (the resolve into the reflection texture): the caller ends the scope (an
//      open run is issued first), NdRfV records every entry again through the renderer's Record* with the
//      per-draw ND hooks and the live path suspended (NdDrSuspendHooks: B = the old path) into one LOAD /
//      STORE scope on T_B, copies the real images into T_A, and compares T_A with T_B in one dispatch of
//      nd_og_compare.comp (mask RT0 | depth | stencil, every pixel of the capture).
//   result NdRfOnSlotCompleted after the slot fence.
// Colour: RGBA16F texels are compared as the float bits texelFetch returns (f16 -> f32 widening is exact
// and injective but for NaN payloads, which a GPU may canonicalise, and f16 denormals, should a GPU flush
// them on fetch: both images are fetched the same way, so only two codes that differ ONLY there would read
// equal; a reflection colour holds neither). Depth as 32-bit words, stencil as the 8-bit value.
// Skips (nd_af_refl_plan.h NdRfSkipReason): no-draws, replay-failed, in-b, live-in-identity, vacuous;
// diag, objects, size, scratch, twins-busy, twin-is-eye, compare-objects; no-block / open-block at frame end.
// One twin set per family (water / environment), swapped in at S: alternating samples never destroy a set; a set whose
// capture changed size is re-created only kNdRfTwinBusyLatches latches after its last use (else twins-busy), since a
// skipped sample leaves no pending result to wait for.
//
// Logcat GTA4ND:
//   af-refl frames=<n> admit=<frames> fam_w=<water admitted frames> fam_e=<env admitted frames>
//     no_admit=<why:n,..> draws_pf=<class-R candidates per admitted frame> why=<NdRfWhy:n> runs_pf= members_pf=
//     segments_pf= issue=<at:n,..> built_kb_pf= plan_members= plan_old= budget0= rf_mb= cache_mb=
//     open_refused= neg_segs= fam=<afx_ok|..:n> link=<NdLinkFail:n> stop=<kNdAfStop|link_<why>:n>
//     pred=<refl heads predicted n >= 2> open=<none|kNdAfCut*:n> live_total=<session members>
//     | o-rf samples= pass= diff= invalid= skips=                                     every 300 frames
//   refl-oracle n=<sample> f=<frame> alt= neg= fam=<water|env> draws=<block draws> entries=<recorded heads>
//     merged=<live members in the block> segments= negsegs= diff_colour= diff_depth= diff_stencil=
//     first=<colour:x,y;depth:x,y;stencil:x,y|-> bbox= px=<compared> <PASS|DIFF|INVALID>
//   refl-oracle-skip f=<frame> alt= reason=<..>

#include "deferred/nd_af_refl_plan.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_refl, 3, "GTA IV/Graphics/Native Renderer",
                      "REFL (design: the header of quest/deferred/nd_af_refl.inc): the reflection captures in the A-full live runs "
                      "(quest/deferred/nd_af_refl.inc), bits: 1 the water reflection (320x180), 2 the "
                      "environment reflection (256x256). Needs gta4_quest_nd_runs 2 and gta4_quest_nd_runs_lean "
                      "64 | 128 | 256. 0 = today's stream")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_refl_family, 6, "GTA IV/Graphics/Native Renderer",
                      "REFL: the A-full family classes a reflection run takes (NdAfFamilyOf mask bits: 2 the "
                      "gta_default pairs, 4 the rest; the shadow bit 8 is ignored)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_refl_block_cache_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "REFL: no new reflection block while reflection-resident blocks reach this many MiB of the "
                      "shared A-full block cache (0 = 12)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_refl_block_build_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "REFL: reflection block bytes built per frame in MiB, out of the global "
                      "gta4_quest_nd_block_build_mb budget (0 = 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_refl_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "O-RF: every N-th reflection redraw frame one reflection capture is recorded twice (the "
                      "visible path into the real images, the old path into scratch twins) and colour + depth + "
                      "stencil compared bit for bit; logcat GTA4ND refl-oracle. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_refl_oracle_alt, 0, "GTA IV/Graphics/Native Renderer",
                      "O-RF path A: 0 identity control (A and B the old path; must PASS), 2 live (A = the merged "
                      "reflection runs, gta4_quest_nd_refl)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_refl_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "O-RF NEGATIVE CONTROLS (must DIFF; only path A of a sample frame's block, whose frame is "
                      "not measured): 1 = k shifted one slot, 2 = the last member of every merged segment of 2+ "
                      "members not drawn. 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdRfLogFrames = 300;
constexpr uint32_t kNdRfResultBytes = 4096;
constexpr uint32_t kNdRfSamplers = 10;  // nd_og_compare.comp: 3 + 3 + 1 + 1 + 1 + 1
constexpr uint64_t kNdRfTwinBusyLatches = 8;  // as the "lost" rule: the GPU is done with a frame by then
}  // namespace

struct Gta4NativeGraphicsSystem::NdAfRfState {
  uint64_t frame_built = 0;   // reflection block bytes built this frame
  uint64_t live_members = 0;  // session: reflection members drawn by live merged runs (O-RF coverage)
  uint64_t latch_count = 0;
  // Resident reflection blocks (ids noted at build; recounted once a frame against the cache).
  std::unordered_set<uint64_t> blocks;
  uint64_t resident = 0;
  uint64_t resident_frame = UINT64_MAX;
  // Log window.
  uint64_t frames = 0, admit_frames = 0, water_frames = 0, env_frames = 0, draws = 0, runs = 0, members = 0,
           segments = 0;
  uint64_t built_bytes = 0, plan_members = 0, plan_old = 0, budget_zero = 0, open_refused = 0, neg_segments = 0;
  std::array<uint64_t, kNdRfFrameWhyCount> no_admit{};
  std::array<uint64_t, kNdRfWhyCount> why{};
  std::array<uint64_t, kNdAfIssueCount> issue{};
  std::array<uint64_t, size_t(kNdRefuseCount) + size_t(kNdAfxCount)> fam{};
  std::array<uint64_t, kNdLinkCount> link{};
  std::array<uint64_t, size_t(kNdAfStopCount) + size_t(kNdLinkCount)> stop{};
  std::array<uint64_t, kNdAfCutCount_> open{};
  uint64_t pred = 0;
  bool logged_on = false;

  // O-RF.
  struct Entry {
    size_t index = 0;
    uint32_t count = 0;
    bool recorded = false;
    NativeRenderingTarget target{};
  };
  struct Oracle {
    bool failed = false;
    uint64_t counter = 0, samples = 0, pass = 0, diff = 0, invalid = 0, rotate = 0;
    std::map<std::string, uint64_t> skips;  // log window
    NdShPhase phase = NdShPhase::kIdle;
    uint32_t alt = 0, neg = 0;
    uint32_t families = 0;  // the family bit this sample takes (one of them)
    NativeSurfaceImage* real_c = nullptr;
    NativeSurfaceImage* real_ds = nullptr;
    std::vector<Entry> entries;
    size_t pending_index = SIZE_MAX;
    NativeRenderingTarget pending_target{};
    uint64_t live_at_s = 0, segments_at_s = 0, neg_at_s = 0;
    uint64_t segments_total = 0, neg_total = 0;
    // Twins: colour (the capture's format and size) and depth-stencil; compare objects; result buffer.
    nd_dr::Image ta_c, tb_c, ta_d, tb_d;
    // One twin set per family: ta_c..tb_d are the set of family index twin_index (0 water, 1 environment),
    // `parked` the other one. Alternating samples (water 320x180 / environment 256x256) swap the sets instead
    // of destroying and re-creating them -- a skipped sample (vacuous, in-b, open-block ..) leaves no
    // `pending` to wait for, so the next sample could otherwise destroy twins that the previous frame's
    // command buffer (S seed, B scope) still uses on the GPU. A set is re-created (its capture changed size /
    // format) only when it was last used more than kNdRfTwinBusyLatches latches ago.
    std::array<nd_dr::Image, 4> parked{};  // ta_c, tb_c, ta_d, tb_d of the other family
    uint32_t twin_index = 0;
    std::array<uint64_t, 2> twin_latch{};   // per family index: the latch of the set's last use (S)
    std::array<bool, 2> twin_used{};
    bool ensure_busy = false;               // NdRfEnsure: refused a re-creation of a recently used set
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
    uint32_t px_expected = 0, pending_families = 0;
    uint32_t draws = 0, heads = 0;
    uint64_t merged = 0, merged_segments = 0, negsegs = 0;
  } o;
};

// ------------------------------------------------------------------------------------- frame --
// NdAfRunsLatch (every frame, before any draw): nothing is admitted until NdAfRfFrame says so.
void Gta4NativeGraphicsSystem::NdAfRfLatch() {
  nd_af_rf_admit_ = false;
  nd_af_rf_families_ = 0;
  nd_rf_frame_ = false;
  if (!nd_af_rf_) [[likely]] return;
  ++nd_af_rf_->latch_count;
  nd_af_rf_->frame_built = 0;
}

// RecordNativeFrame, after the reflection and shadow policies (skip_* / *_off / min indices) and before
// the record loop (next to NdAfShFrame: nd_sh_frame_ is decided).
void Gta4NativeGraphicsSystem::NdAfRfFrame(bool skip_water, bool water_off, uint32_t water_min_indices, bool skip_env,
                                          bool env_off, bool diagnostic_frame) {
  const uint32_t bits = REXCVAR_GET(gta4_quest_nd_refl);
  const uint32_t period = REXCVAR_GET(gta4_quest_refl_oracle);
  if (!(bits & kNdRfBitsAll) && !period) [[likely]] return;  // (a pending O-RF result is still read)
  if (!nd_af_rf_) nd_af_rf_ = std::make_shared<NdAfRfState>();
  NdAfRfState& rf = *nd_af_rf_;
  NdAfRfState::Oracle& o = rf.o;
  ++rf.frames;
  if (o.pending && rf.latch_count - o.pending_latch > 8) {
    o.pending = false;
    ++o.skips["lost"];
    NdLog(fmt::format("refl-oracle-skip f={} alt={} reason=lost", o.pending_frame, o.alt));
  }
  NdRfFrameIn in;
  in.bits = bits & kNdRfBitsAll;
  in.skip_water = skip_water;
  in.water_off = water_off;
  in.water_min_indices = water_min_indices;
  in.skip_env = skip_env;
  in.env_off = env_off;
  // The families this frame redraws completely (the oracle's candidates, the admission's upper bound).
  // (An identity sample needs no bit: alt 0 compares the old path with itself on any redrawn family.)
  NdRfFrameIn redraw = in;
  redraw.bits = kNdRfBitsAll;
  const uint32_t redrawn = NdRfFrameFamilies(redraw);
  bool sample = false;
  if (period && redrawn && !diagnostic_frame && !o.failed && !o.pending && !nd_og_frame_ && !nd_ov_frame_ &&
      !nd_la_oracle_frame_ && !nd_r3_oracle_frame_ && !nd_sh_frame_ && !IsNativeGpuProfileFrameActive()) {
    sample = ++o.counter % period == 0;
  }
  const uint32_t alt = REXCVAR_GET(gta4_quest_refl_oracle_alt) == 0 ? 0u : 2u;
  // (As SH3: the lean bits this frame's live path runs with, latched in NdAfRunsLatch.)
  const uint32_t lean = g_nd_af_lean;
  NdRfFrameState st;
  st.diagnostic = diagnostic_frame;
  st.live = nd_af_live_frame_ && nd_af_block_frame_ && nd_af_runs_frame_ && nd_frame_active_;
  st.lean_ok = (lean & kNdAfRfLeanNeeded) == kNdAfRfLeanNeeded;
  st.og = nd_og_frame_;
  st.identity_sample = sample && alt == 0;
  // (Override fix) the reflection PSs' forward-fog overrides are modern-only (nd_masks.inc
  // NdOverrideStockable): this frame's pipelines may select them when Modern shaders are on (the setting
  // GetOrCreateDrawPipeline's ResolvePipelineShaderOverrides reads for this frame).
  st.modern = modern_shader_frame_.settings().enabled && shader_override_mode_ != ShaderOverrideMode::kStock;
  uint32_t families = 0;
  const uint8_t why = NdRfFrameWhy(in, st, &families);
  if (why != kNdRfFrameWhyCount) {
    ++rf.no_admit[why];
  } else {
    nd_af_rf_admit_ = true;
    nd_af_rf_families_ = families;
    ++rf.admit_frames;
    if (families & kNdRfBitWater) ++rf.water_frames;
    if (families & kNdRfBitEnv) ++rf.env_frames;
  }
  if (!rf.logged_on && (bits & kNdRfBitsAll)) {
    rf.logged_on = true;
    NdLog(fmt::format("af-refl on bits={:#x} family={:#x} lean={} runs={} (REFL: reflection captures in the "
                      "A-full live runs)",
                      bits, REXCVAR_GET(gta4_quest_refl_family), lean, REXCVAR_GET(gta4_quest_nd_runs)));
  }
  if (!sample) return;
  // The sampled family: the admitted ones on a live sample (else vacuous), the redrawn ones on an identity
  // sample; both present -> alternate.
  const uint32_t candidates = alt != 0 ? (nd_af_rf_admit_ ? nd_af_rf_families_ : 0u) : redrawn;
  if (!candidates) return;
  uint32_t pick = candidates;
  if (candidates == kNdRfBitsAll) pick = (o.rotate++ & 1) ? kNdRfBitEnv : kNdRfBitWater;
  nd_rf_frame_ = true;
  o.phase = NdShPhase::kArmed;
  o.alt = alt;
  o.neg = alt != 0 ? std::min<uint32_t>(REXCVAR_GET(gta4_quest_refl_oracle_neg), 2) : 0u;
  o.families = pick;
  o.real_c = o.real_ds = nullptr;
  o.entries.clear();
  o.pending_index = SIZE_MAX;
}

// NdAfRunsEndFrame.
void Gta4NativeGraphicsSystem::NdAfRfEndFrame() {
  if (!nd_af_rf_) [[likely]] return;
  NdAfRfState& rf = *nd_af_rf_;
  NdAfRfState::Oracle& o = rf.o;
  if (nd_rf_frame_ && (o.phase == NdShPhase::kArmed || o.phase == NdShPhase::kInBlock)) {
    const char* reason = o.phase == NdShPhase::kArmed ? "no-block" : "open-block";
    ++o.skips[reason];
    NdLog(fmt::format("refl-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
  }
  o.phase = NdShPhase::kIdle;
  o.entries.clear();
  o.pending_index = SIZE_MAX;
  nd_rf_frame_ = false;
  nd_af_rf_admit_ = false;
  nd_af_rf_families_ = 0;
  if (rf.frames < kNdRfLogFrames) return;
  const double admit = rf.admit_frames ? double(rf.admit_frames) : 1.0;
  const auto list = [](const auto& counts, const auto& names) {
    std::string out;
    for (size_t i = 0; i < counts.size(); ++i)
      if (counts[i]) out += fmt::format("{}{}:{}", out.empty() ? "" : ",", names[i], counts[i]);
    return out.empty() ? std::string("-") : out;
  };
  std::string skips;
  for (const auto& [reason, n] : o.skips) skips += fmt::format("{}{}:{}", skips.empty() ? "" : ",", reason, n);
  const uint64_t cache_mb = nd_af_block_ ? nd_af_block_->cache.cache_bytes >> 20 : 0;
  std::array<const char*, size_t(kNdRefuseCount) + size_t(kNdAfxCount)> fam_names{};
  for (size_t i = 0; i < fam_names.size(); ++i) fam_names[i] = i < kNdRefuseCount ? kNdRefuseNames[i] : nullptr;
  static constexpr const char* kAfxNames[kNdAfxCount] = {"afx_ok", "afx_base", "afx_ps_dyn_vps", "afx_maxregs"};
  for (size_t i = 0; i < kNdAfxCount; ++i) fam_names[kNdRefuseCount + i] = kAfxNames[i];
  std::array<std::string, size_t(kNdAfStopCount) + size_t(kNdLinkCount)> stop_names{};
  for (size_t i = 0; i < stop_names.size(); ++i)
    stop_names[i] = i < kNdAfStopCount ? std::string(kNdAfStopNames[i])
                                       : std::string("link_") + kNdLinkFailNames[i - kNdAfStopCount];
  std::array<const char*, size_t(kNdAfStopCount) + size_t(kNdLinkCount)> stop_ptrs{};
  for (size_t i = 0; i < stop_ptrs.size(); ++i) stop_ptrs[i] = stop_names[i].c_str();
  NdLog(fmt::format(
      "af-refl frames={} admit={} fam_w={} fam_e={} no_admit={} draws_pf={:.1f} why={} runs_pf={:.1f} "
      "members_pf={:.1f} segments_pf={:.1f} issue={} built_kb_pf={:.1f} plan_members={} plan_old={} budget0={} "
      "rf_mb={} cache_mb={} open_refused={} neg_segs={} fam={} link={} stop={} pred={} open={} live_total={} | "
      "o-rf samples={} pass={} diff={} invalid={} skips={}",
      rf.frames, rf.admit_frames, rf.water_frames, rf.env_frames, list(rf.no_admit, kNdRfFrameWhyNames),
      double(rf.draws) / admit, list(rf.why, kNdRfWhyNames), double(rf.runs) / admit, double(rf.members) / admit,
      double(rf.segments) / admit, list(rf.issue, kNdAfIssueNames), double(rf.built_bytes) / 1024.0 / admit,
      rf.plan_members, rf.plan_old, rf.budget_zero, rf.resident >> 20, cache_mb, rf.open_refused, rf.neg_segments,
      list(rf.fam, fam_names), list(rf.link, kNdLinkFailNames), list(rf.stop, stop_ptrs), rf.pred,
      list(rf.open, kNdAfCutNames), rf.live_members, o.samples, o.pass, o.diff, o.invalid,
      skips.empty() ? "-" : skips));
  rf.frames = rf.admit_frames = rf.water_frames = rf.env_frames = rf.draws = rf.runs = rf.members = rf.segments = 0;
  rf.built_bytes = rf.plan_members = rf.plan_old = rf.budget_zero = rf.open_refused = rf.neg_segments = 0;
  rf.no_admit = {};
  rf.why = {};
  rf.issue = {};
  rf.fam = {};
  rf.link = {};
  rf.stop = {};
  rf.open = {};
  rf.pred = 0;
  o.skips.clear();
}

// ------------------------------------------------------------------------------- admission --
// NdAfRunClass (nd_af_shadow.inc) for a draw into a reflection target on an admitted frame: kNdAfRunRefl or
// kNdAfRunNone (a reflection target is never the shadow atlas: it has a colour attachment).
uint8_t Gta4NativeGraphicsSystem::NdAfRfRunClass(const NativeCommand& command, const NativeRenderingTarget& target,
                                                 bool count) {
  // (As SH3) the P-S2 debug index cap changes how draws are recorded on the old path; a member proven at
  // the head is drawn whole.
  if (g_quest_debug_draw.index_cap) [[unlikely]] return kNdAfRunNone;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) return kNdAfRunNone;
  const NativeShader* ps = state->pixel_shader_resource;
  NdRfDrawIn d;
  d.is_reflection = target.is_reflection;
  d.family = uint32_t(target.reflection.family);
  d.color_attachment_mask = target.color_attachment_mask;
  d.samples = uint32_t(target.samples);
  d.uses_presenter = target.uses_presenter;
  d.temporal = target.temporal_shader;
  d.has_ps = ps != nullptr;
  d.water_ps = ps && ps->water_surface;
  d.light_role = command.lighting.role != LightPassRole::kNone;
  const uint8_t why = NdRfClassOf(d, nd_af_rf_families_);
  if (count && nd_af_rf_) {
    ++nd_af_rf_->draws;
    ++nd_af_rf_->why[why];
  }
  return why == kNdRfOk ? kNdAfRunRefl : kNdAfRunNone;
}

// NdAfLiveAccept: the family classes a reflection run takes (never the shadow families).
uint32_t Gta4NativeGraphicsSystem::NdAfRfFamilyMask() {
  return REXCVAR_GET(gta4_quest_refl_family) & ~kNdAfFamilyShadow;
}

// NdAfBlockFlush: the block bytes a reflection run may build now (nd_af_refl_plan.h NdRfBudget).
uint64_t Gta4NativeGraphicsSystem::NdAfRfBudgetLeft(uint64_t global_left) {
  if (!nd_af_rf_ || !nd_af_block_) return global_left;
  NdAfRfState& rf = *nd_af_rf_;
  const NdAfBlockCache& cache = nd_af_block_->cache;
  // Resident bytes: recounted once a frame (blocks leave only by the shared LRU / a consolidation / a drop).
  if (rf.resident_frame != cache.frame) {
    rf.resident_frame = cache.frame;
    rf.resident = 0;
    for (auto it = rf.blocks.begin(); it != rf.blocks.end();) {
      const auto found = cache.blocks.find(*it);
      if (found == cache.blocks.end()) {
        it = rf.blocks.erase(it);
      } else {
        rf.resident += found->second.bytes;
        ++it;
      }
    }
  }
  const uint32_t cache_mb = REXCVAR_GET(gta4_quest_refl_block_cache_mb);
  const uint32_t build_mb = REXCVAR_GET(gta4_quest_refl_block_build_mb);
  const uint64_t cap = uint64_t(cache_mb ? cache_mb : 12) << 20;
  const uint64_t frame = uint64_t(build_mb ? build_mb : 1) << 20;
  const uint64_t left = NdRfBudget(global_left, frame - std::min(frame, rf.frame_built), rf.resident, cap);
  if (!left) ++rf.budget_zero;
  return left;
}

void Gta4NativeGraphicsSystem::NdAfRfNoteBuilt(uint64_t bytes, uint32_t members, uint32_t old_members,
                                              uint64_t new_block) {
  if (!nd_af_rf_) return;
  NdAfRfState& rf = *nd_af_rf_;
  rf.frame_built += bytes;
  rf.built_bytes += bytes;
  rf.plan_members += members;
  rf.plan_old += old_members;
  if (new_block && nd_af_block_ && rf.blocks.insert(new_block).second) {
    const auto found = nd_af_block_->cache.blocks.find(new_block);
    if (found != nd_af_block_->cache.blocks.end()) rf.resident += found->second.bytes;
  }
  if (rf.blocks.size() > 65536) rf.blocks.clear();  // (never in practice: a few hundred blocks; recount next frame)
}

// NdAfLiveDraw, at a reflection run's head: the frame admitted the reflection scope (lean bits checked there).
bool Gta4NativeGraphicsSystem::NdAfRfOpenOk() {
  if (nd_af_rf_admit_) return true;
  if (nd_af_rf_) ++nd_af_rf_->open_refused;
  return false;
}

// NdAfLiveIssue (a reflection run of the visible path): the negative control of an O-RF sample's block.
uint32_t Gta4NativeGraphicsSystem::NdAfRfNegLive() {
  if (!nd_rf_frame_ || !nd_af_rf_) [[likely]] return 0;
  const NdAfRfState::Oracle& o = nd_af_rf_->o;
  return o.phase == NdShPhase::kInBlock ? o.neg : 0u;
}

void Gta4NativeGraphicsSystem::NdAfRfNoteNegSegment() {
  if (!nd_af_rf_) return;
  ++nd_af_rf_->neg_segments;
  ++nd_af_rf_->o.neg_total;
}

// The coded diagnostics (nd_af_shadow_plan.h kNdShDiag* kinds): feed facts / link, the look-ahead's stop at
// a reflection head, the live open. Recorder thread, admitted frames only.
void Gta4NativeGraphicsSystem::NdAfRfNoteDiag(uint8_t kind, uint8_t why) {
  if (!nd_af_rf_) return;
  NdAfRfState& rf = *nd_af_rf_;
  switch (kind) {
    case kNdShDiagFacts:
      if (why < rf.fam.size()) ++rf.fam[why];
      break;
    case kNdShDiagLink:
      if (why < rf.link.size()) ++rf.link[why];
      break;
    case kNdShDiagStop:
      if (why < rf.stop.size()) ++rf.stop[why];
      break;
    case kNdShDiagPred:
      ++rf.pred;
      break;
    case kNdShDiagOpen:
      if (why < rf.open.size()) ++rf.open[why];
      break;
    default:
      break;
  }
}

void Gta4NativeGraphicsSystem::NdAfRfNoteIssue(uint8_t at, uint64_t members, uint32_t segments) {
  if (!nd_af_rf_) return;
  NdAfRfState& rf = *nd_af_rf_;
  ++rf.runs;
  rf.members += members;
  rf.segments += segments;
  if (at < rf.issue.size()) ++rf.issue[at];
  rf.live_members += members;
  rf.o.segments_total += segments;
}

// --------------------------------------------------------------------------------------- O-RF --
// The record loop (nd_rf_frame_): at a draw (`target` = its target as recorded) or another command (`target`
// null; render phase markers included). 1 = S (seed before this draw), 2 = V (replay + compare before this
// command); the caller ends the open scope first.
uint32_t Gta4NativeGraphicsSystem::NdRfCheck(const NativeCommand& command, const NativeRenderingTarget* target,
                                             size_t command_index, bool diag) {
  if (!nd_af_rf_) return 0;
  NdAfRfState::Oracle& o = nd_af_rf_->o;
  const auto skip = [&](const char* reason) {
    o.phase = NdShPhase::kDone;
    o.entries.clear();
    o.pending_index = SIZE_MAX;
    ++o.skips[reason];
    NdLog(fmt::format("refl-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
    return 0u;
  };
  const bool draw = target != nullptr;
  bool refl = false;
  NativeSurfaceImage* colour = nullptr;
  NativeSurfaceImage* depth = nullptr;
  if (draw) {
    colour = target->color_surfaces[0];
    depth = target->depth_stencil_attachment_active ? target->depth_surface : nullptr;
    refl = NdRfOracleTarget(target->is_reflection, uint32_t(target->reflection.family), o.families,
                            target->color_attachment_mask, uint32_t(target->samples), colour != nullptr,
                            depth != nullptr) &&
           colour->samples == VK_SAMPLE_COUNT_1_BIT && target->color_formats[0] == colour->format &&
           (!depth || (depth->samples == VK_SAMPLE_COUNT_1_BIT && target->depth_format == depth->format));
  }
  const bool same = refl && colour == o.real_c && depth == o.real_ds;
  const uint8_t step = NdShStep(o.phase, draw, refl, same, command.type == CommandType::kRenderPhaseMarker);
  switch (step) {
    case kNdShStepS:
      if (diag) return skip("diag");
      if (colour->width != depth->width || colour->height != depth->height) return skip("size");
      o.real_c = colour;
      o.real_ds = depth;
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

// What the visible path recorded for the draw NdRfCheck admitted (the record loop's nd_after_draw).
void Gta4NativeGraphicsSystem::NdRfAfterDraw(size_t command_index, size_t count, bool recorded) {
  if (!nd_af_rf_) return;
  NdAfRfState::Oracle& o = nd_af_rf_->o;
  if (o.phase != NdShPhase::kInBlock || o.pending_index != command_index) return;
  o.pending_index = SIZE_MAX;
  NdAfRfState::Entry& e = o.entries.emplace_back();
  e.index = command_index;
  e.count = uint32_t(count);
  e.recorded = recorded;
  e.target = o.pending_target;
}

// NdAfHeadSkip: a member the head issue drew is an entry of the open block (same target as the head's).
void Gta4NativeGraphicsSystem::NdRfNoteSkipped(size_t index) {
  if (!nd_af_rf_) return;
  NdAfRfState::Oracle& o = nd_af_rf_->o;
  if (o.phase != NdShPhase::kInBlock || o.entries.empty() || index >= current_frame_.size()) return;
  NdAfRfState::Entry e = o.entries.back();
  e.index = index;
  e.count = 1;
  e.recorded = true;
  o.entries.push_back(std::move(e));
}

// Twins T_A / T_B (colour and depth-stencil in the capture's formats and size), the result buffer.
bool Gta4NativeGraphicsSystem::NdRfEnsure() {
  NdAfRfState::Oracle& o = nd_af_rf_->o;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const uint32_t w = o.real_c->width, h = o.real_c->height;
  const VkImageAspectFlags ds_aspect = o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  const auto match = [&](const nd_dr::Image& t, VkFormat format, VkImageAspectFlags aspect) {
    return t.image && t.width == w && t.height == h && t.format == format && t.aspect == aspect;
  };
  o.ensure_busy = false;
  if (!match(o.ta_c, o.real_c->format, VK_IMAGE_ASPECT_COLOR_BIT) ||
      !match(o.tb_c, o.real_c->format, VK_IMAGE_ASPECT_COLOR_BIT) ||
      !match(o.ta_d, o.real_ds->format, ds_aspect) || !match(o.tb_d, o.real_ds->format, ds_aspect)) {
    // Never destroy a set an in-flight frame may still use (its last S within the busy window).
    const uint32_t ti = o.twin_index < 2 ? o.twin_index : 0u;
    if (o.twin_used[ti] && nd_af_rf_->latch_count - o.twin_latch[ti] <= kNdRfTwinBusyLatches) {
      o.ensure_busy = true;
      return false;
    }
    for (nd_dr::Image* t : {&o.ta_c, &o.tb_c, &o.ta_d, &o.tb_d}) nd_dr::DestroyImage(vulkan_device, *t);
    if (!(ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
        !nd_dr::CreateImage(vulkan_device, o.real_c->format, VK_IMAGE_ASPECT_COLOR_BIT, w, h, o.ta_c) ||
        !nd_dr::CreateImage(vulkan_device, o.real_c->format, VK_IMAGE_ASPECT_COLOR_BIT, w, h, o.tb_c) ||
        !nd_dr::CreateImage(vulkan_device, o.real_ds->format, ds_aspect, w, h, o.ta_d) ||
        !nd_dr::CreateImage(vulkan_device, o.real_ds->format, ds_aspect, w, h, o.tb_d)) {
      for (nd_dr::Image* t : {&o.ta_c, &o.tb_c, &o.ta_d, &o.tb_d}) nd_dr::DestroyImage(vulkan_device, *t);
      o.failed = true;
      NdLog("refl-oracle: scratch twin creation failed (oracle off)");
      return false;
    }
    NdLog(fmt::format("refl-oracle: scratch twins {}x{} colour={} depth={} aspect={:#x}", w, h,
                      uint32_t(o.real_c->format), uint32_t(o.real_ds->format), uint32_t(ds_aspect)));
  }
  if (!o.result.buffer) {
    if (!CreateNativeUploadBuffer(kNdRfResultBytes, o.result, true)) {
      o.result = NativeUploadBuffer{};
      return false;
    }
    o.result_coherent = (vulkan_device->memory_types().host_coherent & (1u << o.result.memory_type)) != 0;
  }
  return true;
}

// The compare pipeline (nd_og_compare.comp, the O-G words; its own objects: one set).
bool Gta4NativeGraphicsSystem::NdRfEnsureCompare() {
  NdAfRfState::Oracle& o = nd_af_rf_->o;
  if (o.compare_tried) return o.compare_ok;
  o.compare_tried = true;
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("refl-oracle: compare objects refused: {} (oracle off)", why));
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
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kNdRfSamplers},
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
  NdLog("refl-oracle: compare objects ready");
  return true;
#endif
}

// S (the caller ended the open scope: the capture's leading clear is applied): the real images -> T_B.
void Gta4NativeGraphicsSystem::NdRfS(VkCommandBuffer command_buffer) {
  NdAfRfState& rf = *nd_af_rf_;
  NdAfRfState::Oracle& o = rf.o;
  const auto skip = [&](const char* reason) {
    o.phase = NdShPhase::kDone;
    o.entries.clear();
    o.pending_index = SIZE_MAX;
    ++o.skips[reason];
    NdLog(fmt::format("refl-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
  };
  if (!o.real_c || !o.real_ds || o.real_c->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      o.real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED || !o.real_c->resource.image || !o.real_ds->resource.image)
    return skip("objects");
  // This family's twin set (the other family's stays parked, untouched, while a frame using it may
  // still be in flight).
  const uint32_t ti = o.families == kNdRfBitEnv ? 1u : 0u;
  if (o.twin_index != ti) {
    std::swap(o.ta_c, o.parked[0]);
    std::swap(o.tb_c, o.parked[1]);
    std::swap(o.ta_d, o.parked[2]);
    std::swap(o.tb_d, o.parked[3]);
    o.twin_index = ti;
  }
  if (!NdRfEnsure()) return skip(o.ensure_busy ? "twins-busy" : "scratch");
  o.twin_used[ti] = true;
  o.twin_latch[ti] = rf.latch_count;
#if REX_PLATFORM_ANDROID
  // The twins must not be eye images (the tape would replay their scope for the right eye).
  for (const nd_dr::Image* t : {&o.ta_c, &o.tb_c, &o.ta_d, &o.tb_d})
    if (quest_stereo::NdTwinView(t->view)) return skip("twin-is-eye");
#endif
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  {
    NativeSurfaceImage& real = *o.real_c;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, o.tb_c.aspect);
    nd_dr::Seed(dfn, command_buffer, real.resource.image, real.layout, sync.stages, sync.access, o.tb_c.aspect, o.tb_c);
  }
  {
    NativeSurfaceImage& real = *o.real_ds;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, o.tb_d.aspect);
    nd_dr::Seed(dfn, command_buffer, real.resource.image, real.layout, sync.stages, sync.access, o.tb_d.aspect, o.tb_d);
  }
  o.live_at_s = rf.live_members;
  o.segments_at_s = o.segments_total;
  o.neg_at_s = o.neg_total;
}

// V (the caller ended the scope; an open run was issued): B into T_B, the real images -> T_A, compare.
void Gta4NativeGraphicsSystem::NdRfV(VkCommandBuffer command_buffer) {
  NdAfRfState& rf = *nd_af_rf_;
  NdAfRfState::Oracle& o = rf.o;
  const auto skip = [&](const std::string& reason) {
    o.entries.clear();
    o.pending_index = SIZE_MAX;
    ++o.skips[reason.substr(0, reason.find(' '))];
    NdLog(fmt::format("refl-oracle-skip f={} alt={} reason={}", diagnostic_submitted_frame_, o.alt, reason));
  };
  if (o.entries.empty() || !o.real_c || !o.real_ds || o.tb_c.layout != nd_dr::AttachmentLayout(o.tb_c) ||
      o.tb_d.layout != nd_dr::AttachmentLayout(o.tb_d))
    return skip("no-s");
  if (!NdRfEnsureCompare()) return skip("compare-objects");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const uint64_t merged = rf.live_members - o.live_at_s;
  const uint64_t merged_segments = o.segments_total - o.segments_at_s;
  const uint64_t negsegs = o.neg_total - o.neg_at_s;
  // --- B: every entry again, the old path, one scope on T_B ---
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  const uint64_t live_before_b = rf.live_members;
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = o.tb_c.view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = o.tb_d.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {o.tb_c.width, o.tb_c.height}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
  info.pDepthAttachment = (o.tb_d.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
  info.pStencilAttachment = (o.tb_d.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  uint32_t heads = 0, failed = 0, draws = 0;
  std::vector<const NativeCommand*> run;
  for (const NdAfRfState::Entry& e : o.entries) {
    if (!e.recorded || !e.count || e.index >= current_frame_.size()) continue;
    NativeRenderingTarget t = e.target;
    t.color_views[0] = o.tb_c.view;
    t.depth_view = o.tb_d.view;
    const NativeCommand& head = Cmd(e.index);
    const size_t end = std::min(current_frame_.size(), e.index + e.count);
    bool recorded = false;
    if (head.type == CommandType::kDrawIndexedPrimitive) {
      uint32_t indices = 0;
      for (size_t i = e.index; i < end; ++i) {
        DrawIndexedPrimitiveCommand d{};
        std::memcpy(&d, Cmd(i).bytes.data(), std::min(sizeof(d), Cmd(i).bytes.size()));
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
  const uint64_t live_in_b = rf.live_members - live_before_b;
  if (const char* reason = NdRfSkipReason(o.alt, heads, failed, merged, live_in_b))
    return skip(fmt::format("{} draws={} failed={} merged={} in_b={}", reason, draws, failed, merged, live_in_b));
  // --- T_A: the visible capture ---
  if (o.real_c->layout == VK_IMAGE_LAYOUT_UNDEFINED || o.real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED)
    return skip("objects");
  for (const auto& [real, twin] : {std::pair{o.real_c, &o.ta_c}, std::pair{o.real_ds, &o.ta_d}}) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real->layout, twin->aspect);
    nd_dr::Seed(dfn, command_buffer, real->resource.image, real->layout, sync.stages, sync.access, twin->aspect, *twin);
  }
  // --- compare T_A (ref) with T_B (alt): colour, depth and stencil of every pixel ---
  const VkDevice device = vulkan_device->device();
  for (nd_dr::Image* t : {&o.ta_c, &o.tb_c, &o.ta_d, &o.tb_d}) {
    NdLaBarrier(dfn, command_buffer, t->image, t->aspect, t->layout, nd_dr::SampledLayout(t->aspect),
                nd_dr::AttachmentStages(*t), nd_dr::AttachmentAccess(*t), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    t->layout = nd_dr::SampledLayout(t->aspect);
  }
  // Bindings 0 / 1: RT0 is the capture's colour (RT1 / RT2 masked off hold the same view: every statically
  // used descriptor must be valid).
  const VkImageLayout cl = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, dl = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
  const std::array<VkDescriptorImageInfo, kNdRfSamplers> images = {{
      {o.sampler, o.ta_c.view, cl},         {o.sampler, o.ta_c.view, cl},         {o.sampler, o.ta_c.view, cl},
      {o.sampler, o.tb_c.view, cl},         {o.sampler, o.tb_c.view, cl},         {o.sampler, o.tb_c.view, cl},
      {o.sampler, o.ta_d.depth_view, dl},   {o.sampler, o.tb_d.depth_view, dl},
      {o.sampler, o.ta_d.stencil_view ? o.ta_d.stencil_view : o.ta_d.depth_view, dl},
      {o.sampler, o.tb_d.stencil_view ? o.tb_d.stencil_view : o.tb_d.depth_view, dl}}};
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
  // (As O-SH) the host zeroes the words first: a sample whose command buffer never executes reads px=0 ->
  // INVALID, never the previous sample's PASS.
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
  const uint32_t mask = NdRfCompareMask((o.tb_d.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0,
                                        (o.tb_d.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0);
  const uint32_t push[4] = {o.tb_c.width, o.tb_c.height, mask, 0};
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline);
  dfn.vkCmdPushConstants(command_buffer, o.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline_layout, 0, 1, &o.set, 0,
                              nullptr);
  dfn.vkCmdDispatch(command_buffer, (o.tb_c.width + 7) / 8, (o.tb_c.height + 7) / 8, 1);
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
  o.pending_latch = rf.latch_count;
  o.pending_families = o.families;
  o.px_expected = o.tb_c.width * o.tb_c.height;
  o.draws = draws;
  o.heads = heads;
  o.merged = merged;
  o.merged_segments = merged_segments;
  o.negsegs = negsegs;
  o.entries.clear();
}

// NdOnSlotCompleted (nd_common.inc): the sample's result.
void Gta4NativeGraphicsSystem::NdRfOnSlotCompleted(uint32_t slot) {
  if (!nd_af_rf_) [[likely]] return;
  NdAfRfState& rf = *nd_af_rf_;
  NdAfRfState::Oracle& o = rf.o;
  if (!o.pending || slot != o.pending_slot || rf.latch_count == o.pending_latch || !o.result.mapping) return;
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
  const uint8_t verdict = NdRfVerdictOf(v[6], o.px_expected, v[0], v[3], v[4]);
  if (verdict == kNdRfPass) ++o.pass;
  else if (verdict == kNdRfDiff) ++o.diff;
  else ++o.invalid;
  const auto xy = [](uint32_t key) {
    return key == 0xFFFFFFFFu ? std::string("-") : fmt::format("{},{}", key & 0xFFFFu, key >> 16);
  };
  std::string first;
  if (v[7] != 0xFFFFFFFFu) first += "colour:" + xy(v[7]);
  if (v[10] != 0xFFFFFFFFu) first += std::string(first.empty() ? "" : ";") + "depth:" + xy(v[10]);
  if (v[11] != 0xFFFFFFFFu) first += std::string(first.empty() ? "" : ";") + "stencil:" + xy(v[11]);
  const std::string bbox = v[5] ? fmt::format("{},{},{},{}", v[13], v[14], v[15], v[16]) : std::string("-");
  NdLog(fmt::format("refl-oracle n={} f={} alt={} neg={} fam={} draws={} entries={} merged={} segments={} negsegs={} "
                    "diff_colour={} diff_depth={} diff_stencil={} first={} bbox={} px={} {}",
                    o.samples, o.pending_frame, o.alt, o.neg, o.pending_families == kNdRfBitEnv ? "env" : "water",
                    o.draws, o.heads, o.merged, o.merged_segments, o.negsegs, v[0], v[3], v[4],
                    first.empty() ? "-" : first, bbox, v[6], kNdRfVerdictNames[verdict]));
}

// NdDestroyObjects (nd_common.inc).
void Gta4NativeGraphicsSystem::NdRfRelease() {
  nd_rf_frame_ = false;
  nd_af_rf_admit_ = false;
  nd_af_rf_families_ = 0;
  if (!nd_af_rf_) return;
  NdAfRfState::Oracle& o = nd_af_rf_->o;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (nd_dr::Image* t : {&o.ta_c, &o.tb_c, &o.ta_d, &o.tb_d}) nd_dr::DestroyImage(vulkan_device, *t);
  for (nd_dr::Image& t : o.parked) nd_dr::DestroyImage(vulkan_device, t);  // the other family's set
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
  nd_af_rf_.reset();
}
