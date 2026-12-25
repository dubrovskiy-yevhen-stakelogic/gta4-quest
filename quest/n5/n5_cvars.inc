// N5 "native light": cvars, the latch and its refusals, the state. Included by graphics_system.cpp inside
// rex::graphics::gta4_native after quest/nfg/n2_cvars.inc (the latch reads N2's MAT bit; the census / ceiling inputs
// are read by nfg_ceiling.inc / nfg_census.inc through member functions defined here and in quest/n5/n5.inc). The pure
// part: quest/n5/n5_plan.h (host test quest/n5/tests/n5_plan_test.cpp).
//
// AS BUILT (steps 0-2): the step-0 measurement inputs (ceiling 131072 lampsx's families, 262144 emis's list), the
// skeleton (role scan, record-time admission counters, log, trip, N5StampSkipped stub) with the value-16 dry run, and
// S-EFT (value 1) with its oracle O-SEFT (128) and control (256). Values 2 / 4 / 8 / 32 / 64 are refused not_built
// (steps 3+: shaders, the list, L live, EM, SUNN).
//
// DEFAULT OFF. gta4_quest_n5 = 0 leaves every frame as today: the latch is one cvar read per present (no state is
// created), every hook one byte / pointer test (n5_, n5_seft_, n5_dry_frame_, n5_seft_sample_, n5_seft_v_).
//   gta4_quest_n5        (uint, hot reload; latched once per present by NfgLatch -> N5Latch, after N2Latch)
//     1    S-EFT: GetOrCreatePipeline's early-fragment-tests rule also takes sun-family pipelines (ps0..ps3) with the
//          depth test OFF and a stencil test that writes nothing (quest_n5::N5EarlyTests). Exact by Vulkan: nothing
//          is written by the tests, so only fragments failing the stencil test stop being shaded. Hot: the pipeline
//          lookup context carries the bit for sun-family draws (NativePipelineLookupContext::n5_seft), so every memo
//          above the key re-keys on a toggle (the N0 bit 1024 precedent) - no generation bump needed.
//     4    L (steps 3-6, quest/n5/n5_l.inc): the tiled lamp pass - each admitted lamp chunk drawn by one
//          re-record of the frame's sun draw with the N5 pipeline / module / list inside the M1 HDR scope, its marks
//          and contributions not recorded. Tolerance class "HDR after light <= 4 ULP p99", alpha policy (a) (RGB only).
//          Refused: la / d5 / stereo / ubo_range / shader (+ the common refusals); mat is retired (N2-MAT live no
//          longer refuses L: the n5 line counts L's chunks on renamed frames, mat=live:,dual).
//     2 / 8 / 32 / 64   em / lt / fused / sunn: refused not_built.
//     16   dry run: the narrow role scan of the lamp block (no NFG Classify) at the plan (N5PlanFrame, after
//          N2PlanFrame): pairs, the R2 1.2 state, the clip class (nd_la.inc NdLaClipOfVs1 on the mark's VS c8-11 /
//          c208-215 when the pair's depth clamps differ), the residue latch, the carrier, segments, caps; then after
//          the prepare walk (N5WalkEnd) the record-time facts: views / samplers under the family stage map, the frame
//          constants PS c12 / c15 / c208 / c209 across a segment, G7 (s / r_eff from VS c212 / c213 of the mark and
//          c213 of the contribution; the unit mesh's insphere is gta4_quest_n5_insphere - 0: unsourced, logged as a
//          ratio). Counters only: no picture change.
//     128  with L latched: O-N5 (gta4_quest_n5_oracle N): every N-th L frame the first chunk is drawn by the title and
//          compared with the N5 draw into a twin (n5_l.inc; n5_cmp.comp, both eyes); gta4_quest_n5_neg 1..9 = the
//          controls c1..c8 on that draw and c9 (806's low7 pass inverted; never in fps runs). With D's live B latched
//          (512, gta4_quest_n5_d 2): O-N5 on the D chunk - every N-th live B frame the whole block is drawn by the
//          title, V draws B and the block's title pairs into the twins (n5_l.inc); the controls c1..c9 and c10 (the
//          z-bin ranges narrowed 10 %: n5_list.h N5DOracleDamage) on V's list. Without L / D:
//          O-SEFT (with gta4_quest_n5_oracle N; needs 1): every N-th S-EFT frame the frame's sun draw is A (the real
//          EFT draw into the real HDR) and B (the same draw replayed with the stock LATE module into twins of its colour
//          / depth-stencil targets seeded from the real ones just before A); both eyes compared byte for byte after
//          the slot fence (n5 seft-sample ... verdict=PASS / FAIL). A FAIL latches S-EFT off (failed) until the cvar
//          changes. The O-D5 method (nd_d5.inc NdD5AtDraw / NdD5Seed / NdD5V).
//     256  the control (with gta4_quest_n5_neg 1; needs 128; never in fps runs): B replays with stencil reference 2 -
//          it must differ (CONTROL_OK); CONTROL_BLIND = the compare is blind.
//   gta4_quest_n5_oracle N, gta4_quest_n5_neg id (uint, hot, 0).
//   gta4_quest_n5_families (0x08 = ps6), gta4_quest_n5_min (4), gta4_quest_n5_max_lamps (128): the dry run's admission.
//   gta4_quest_n5_latch (1): the residue latch: 1 spatial (footprints), 0 the rest of the frame.
//   gta4_quest_n5_clip_high (1): (the C3 stencil wrap fix) 1 = the rule (high_ok admitted),
//          the DEFAULT (the tolerance verdict does not count a stencil-only difference, the 1 px ff_to_x d810 byte of
//          the h23 ghost scene carries no colour). 0 = strict: a clip high_ok pair (the lamp mesh crosses the near
//          plane; mark depth clamp 1, contribution 0) is refused (why clip) and is a residue source (latch) - fewer
//          native lamps, opt-in.
//   gta4_quest_n5_clip_k (1.00001): (the point-lamp clip bound) the |u| bound NdLaClipOfVs1 uses on the POINT path of a
//          vs1 -> vs3 pair (quest/deferred/nd_la_clip.h: vs1 normalises the vertex, |u| <= 1 + 2^-21 on the domain).
//          Below 2: that k (at least kNdLaPointKTight = 1 + 1e-5) where the mark's AND the contribution's position
//          streams pass the vertex-buffer check (NdLaMeshCheckBE), 2 where a stream cannot be checked, clip unknown
//          where one fails it (out of the domain). >= 2: the earlier bound everywhere (O-N5's share control: today's
//          share; never a picture change - both bounds are conservative). Snapshot per frame (n5_plan.h N5PointKOf /
//          N5PairPointK).
//   gta4_quest_n5_segs (2): live segments per frame (1..quest_n5::kN5MaxChunks = 16). Every L chunk re-records the
//          carrier (a full-screen sun-family pass per eye), so a higher cap is a GPU-cost question: raise it only on a
//          measured gpu_ms per chunk (the L smoke run) against the title lamps it replaces.
//   gta4_quest_n5_wk (1): the plan's command list (the compact list + each pair's facts) is built by the render worker
//          as it retains the frame's commands (n5.inc N5WorkerNote); the recorder only checks it against its array,
//          applies the footprints and scans. 0 = the recorder walks every command itself.
//   gta4_quest_n5_wk_check (600): every N-th frame planned from the worker's list the recorder walks too and compares the
//          two field by field ("n5 wk-mismatch" + wk=..,chk_mis); a mismatch plans that frame and the next N from the
//          walk. 0 = off.
//   gta4_quest_n5_ceil_fam (0x08): ceiling 131072 lampsx's contribution families (1 << NdFamily; 0x3E = the "all
//          unshadowed families" variant, run once for comparison).
//   gta4_quest_n5_emis_ps ("" ): extra emissive PS hashes for ceiling 262144 / the census (kN5EmissivePs[] is empty in
//          this build: fill it - or this cvar - from the census' l_other_ps).
//   gta4_quest_n5_insphere (0.0): G7's unit-mesh insphere (from a dumped mark VB); 0 = unsourced. (with
//          gta4_quest_n5_g7 1 a value > 0 only LOWERS the insphere sourced from the drawn meshes.)
//   gta4_quest_n5_g7 (0): (kept as built, not developed further) 0 = the earlier rule (G7 counted, not refused) - the
//          DEFAULT: under the tolerance the G7 shell (<= ~100 px per eye) is far below the 0.05 % budget and
//          enforcement only costs native share.
//          1 = G7 enforced (opt-in): a lamp pair is admitted only
//          when the unit hull of its mark AND of its contribution, sourced at record time from the draws themselves
//          (n5.inc N5HullOf: quest/deferred/nd_la_clip.h NdLaHullBE), contains the support sphere with a margin
//          (ratio x insphere >= 1 + 1e-4, n5_plan.h N5G7FactsOf); cone marks, a mark / contribution c209 / c208.x
//          mismatch and unverified hulls refuse (why g7; the n5 line's g7x= by reason).
// Refusals (quest_n5::N5Latch; "n5 refused" on a change): a debug.gta4.nfg_ceiling bit (all), not built (2 4 8 32 64),
// depends (oracle without seft, neg without oracle), no timestamps (1 / 128 / 256), the trip, failed (an O-SEFT FAIL);
// la / d5 / stereo refuse L only (not built); mat never refuses. The dry run is never refused by la / d5:
// it only counts.
// GPU SAFETY: N5's own quest_nfg::NfgTrip (60 ms floor, 2x median for 3 frames, 200 ms absolute) fed by N0's frame
// bracket (NfgFrameStart opens it while a work bit is latched); a trip records the bits, the next latch refuses them.
// LINE (logcat GTA4NFG, every ~5 s while the cvar is set, once more after it goes to 0): see quest/n5/n5.inc N5Log.

REXCVAR_DEFINE_UINT32(gta4_quest_n5, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 native light bits: 1 S-EFT (early tests for "
                      "depth-off stencil-read sun pipelines, exact), 4 L (tiled lamps, tolerance class), 16 dry run "
                      "(lamp role scan + admission counters), 128 oracle (O-N5 with 4, else O-SEFT), 256 its control; "
                      "2 em / 8 lt / 32 fused / 64 sunn are not built. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 O-SEFT (with gta4_quest_n5 bits 1 + 128): every N-th S-EFT frame the sun draw is replayed "
                      "with the stock late module into twins and compared, both eyes. 0 = off (fps runs)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 negative control (with gta4_quest_n5 bit 256; never in fps runs). With L: O-N5 c1..c9 "
                      "(1 v4 x1.02, 2 last lamp dropped, 3 tiles shifted, 4 right eye damaged, 5 depth +1e-3, 6 RT1 "
                      "xy swap, 7 1 px shift, 9 the 806 stencil byte's low7 pass inverted: must FAIL; 8 list "
                      "reversed: informative, passes the class). Without L: "
                      "1 = O-SEFT's replay with stencil reference 2 (must differ). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_families, 0x08, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: contribution families admitted (1 << NdFamily: 0x02 ps4, 0x04 ps5, 0x08 ps6, "
                      "0x10 ps9; ps14 never). Default 0x08 = ps6")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_min, 4, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: a segment with fewer lamps stays title")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_max_lamps, 128, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: lamps per L draw (a longer segment splits; smoke runs use 8)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_latch, 1, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: the stencil-residue latch. 1 = spatial (a residue-capable pair "
                      "latches only the later pairs whose screen footprint may overlap its own; unknown footprints "
                      "latch the rest of the frame), 0 = every later pair of the frame (the first build)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_clip_high, 1, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: 1 = the rule (high_ok admitted; its rare 1 px stencil-"
                      "only difference is not counted by the tolerance). 0 = strict - a clip high_ok lamp pair "
                      "(mesh crossing the near plane, mark and contribution depth clamps differ) stays title and "
                      "latches as a residue source. Default 1")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_n5_clip_k, 1.00001, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: the point-lamp |u| bound of the clip class (vs1 normalises the "
                      "vertex: |u| <= 1 + 2^-21). Below 2: used (raised to 1.00001) where both lamp meshes pass the "
                      "vertex-buffer check; 2 = the earlier bound everywhere (the share control). Default 1.00001")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_segs, 2, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: live segments per frame (1..16; the rest stay title, segcap). "
                      "Each L chunk re-records the carrier (a full-screen pass): raise only on a measured gpu_ms per "
                      "chunk. Default 2 (the first build)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_wk, 1, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: the plan's lamp command list is built by the render worker as it "
                      "assembles the frame (the recorder no longer walks every command). 0 = the recorder walks")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_wk_check, 600, "GTA IV/Graphics/Native Renderer",
                      "N5: every N-th frame planned from the worker's list is also walked by the recorder "
                      "and compared field by field (a mismatch: logged, that frame and the next N planned from the "
                      "walk). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_ceil_fam, 0x08, "GTA IV/Graphics/Native Renderer",
                      "N5 step 0: ceiling 131072 (lampsx) contribution families (1 << NdFamily; default 0x08 = ps6 "
                      "= the set L can take; 0x3E = every unshadowed family, run once for comparison)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(gta4_quest_n5_emis_ps, "", "GTA IV/Graphics/Native Renderer",
                      "N5 step 0: emissive pixel-shader hashes (hex, comma separated) added to kN5EmissivePs[] for "
                      "ceiling 262144 (emis) and the census' emis_* fields. Empty + empty list: the emis arm is refused")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_n5_insphere, 0.0, "GTA IV/Graphics/Native Renderer",
                      "N5 dry run: the unit lamp mesh's insphere radius for G7 (s * insphere >= r_eff); 0 = "
                      "unsourced (G7 logged as the ratio s / r_eff, not refused). With gta4_quest_n5_g7 1 a "
                      "value > 0 only lowers the insphere sourced from the drawn meshes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_g7, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 L / dry run: 1 = G7 enforced - a lamp pair is admitted only when the unit hull "
                      "of its mark and contribution, sourced from the drawn meshes, contains the support sphere "
                      "(ratio x insphere >= 1 + 1e-4); cone marks, mark / contribution register mismatches and "
                      "unverified hulls stay title. 0 = the earlier rule (unsourced, admitted). Default 0 ( "
                      "under the tolerance verdict the G7 shell is below the budget; enforcement costs native share)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (S0) D, the lamp pass replacement: the dry plan. Default off.
// D is gta4_quest_n5 bit 512 (kN5D); its cvars are DEFINED in quest/n5/n5_d_cvars.cpp (their own TU: storage here
// would join graphics_system.cpp's merged globals and move the N5-off path's offsets): gta4_quest_n5_d (uint, hot):
//   the mode while bit 512 is latched (0 / 1 = the dry plan; >= 2 not_built), read only
//          then; gta4_quest_n5d_t (double, 0.125): T; gta4_quest_n5_dump (uint, 0): the lamp dump every N-th D frame.
REXCVAR_DECLARE(uint32_t, gta4_quest_n5_d);
REXCVAR_DECLARE(double, gta4_quest_n5d_t);
REXCVAR_DECLARE(uint32_t, gta4_quest_n5_dump);
//   (LAMPVOL) gta4_quest_lamp_vol (uint, 0): K1, the PS12 light volume pairs removed (1 the VS6 ones, 2 all);
//          gta4_quest_lamp_max (uint, 0): K2, the limit of title-drawn NEAR / LEFT pairs; properties debug.gta4.lampvol
//          / debug.gta4.lampmax win when set (n5.inc N5LampLever, re-read every 64th walk end). Live B only; K1 only
//          while gta4_quest_dof is false (quest/ps12/ps12_k1.h K1Allowed).
REXCVAR_DECLARE(uint32_t, gta4_quest_lamp_vol);
REXCVAR_DECLARE(uint32_t, gta4_quest_lamp_max);
//   (S1) gta4_quest_n5d_ceiling (uint, 0): 1 = nearx, D's ceiling arm (the NEAR pairs skipped by the role skip,
//          nothing drawn in their place; picture wrong); 3 = nearc (the NEAR contributions only, the marks recorded),
//          4 = nearm (the NEAR marks only); read only with 512.
REXCVAR_DECLARE(uint32_t, gta4_quest_n5d_ceiling);
//   (S2) gta4_quest_n5_d 2 = live B (the FAR lamps drawn by the B draw at the block's head, NEAR / LEFT by the title
//          in place after it); gta4_quest_n5d_discard (uint, 1): the B module's discard arm (an empty tile, the sky
//          and a zero sum write nothing; 0 = they add +0); read only with 512 and mode 2.
REXCVAR_DECLARE(uint32_t, gta4_quest_n5d_discard);
//   (S3) gta4_quest_n5d_quads (uint, 0): live B as tile quads (own pipeline, only the non-empty tiles, the analytic
//          ray); gta4_quest_n5d_bdiag (uint, 0): live B's diagnostic arm (1 the list emptied, 2 the output discarded;
//          picture wrong); both read with 512 and mode 2 only, latched per frame at the walk end (DState::b_quads /
//          b_diag).
REXCVAR_DECLARE(uint32_t, gta4_quest_n5d_quads);
REXCVAR_DECLARE(uint32_t, gta4_quest_n5d_bdiag);
//   gta4_quest_n5d_twin (uint, 0): the twin self-check - on an O-N5-on-live-B ORACLE sample (no control) V also draws
//          the undamaged twin ALT0 exactly as on a control sample (n5_list.h N5DR8TwinArmed); the line's dm= must be 0
//          px on every eye-sample (run_validate --n5d-twin, n5_ab.sh dtwin). Read per D sample.
REXCVAR_DECLARE(uint32_t, gta4_quest_n5d_twin);
//   (n5res) gta4_quest_n5d_xl (uint, 0): bit 1 = live B's XL layout class allowed (eyes of 2117..2916 tiles), drawn by
//          the XL module builds N5DXlSpv (quest/n5/n5_d_cvars.cpp: 0 shipped form, 1 bdiag 2); read at the walk end.
REXCVAR_DECLARE(uint32_t, gta4_quest_n5d_xl);
//   (O-N5 on the XL class) gta4_quest_n5_neg_xl (uint, hot, 0): c3's XL variant (n5_list.h N5DXlHoleDamage), only
//          with gta4_quest_n5_neg 3 on an O-N5-on-live-B sample whose list is XL: 0 = c3 as before (the 3 x 3 hole at
//          each lamp's centre); bit 1 = every reached tile >= 2116 emptied instead, bit 2 = every reached tile of the
//          last column / row; the l-sample line's xl= carries hole:<mask>. Read per V sample (n5_l.inc); defined in
//          quest/n5/n5_d_cvars.cpp.
REXCVAR_DECLARE(uint32_t, gta4_quest_n5_neg_xl);
const uint32_t* N5DXlSpv(uint32_t which, size_t* bytes);

namespace {
// The emissive list (kN5EmissivePs[] + gta4_quest_n5_emis_ps), re-parsed when the cvar text changes (recorder only).
struct N5EmisList {
  std::string text = "\x01";  // (never a cvar value: the first call parses)
  std::vector<uint64_t> list;
};
N5EmisList& N5Emis() {
  static N5EmisList e;
  const std::string t = REXCVAR_GET(gta4_quest_n5_emis_ps);
  if (t != e.text) {
    e.text = t;
    e.list = quest_n5::N5ParseHashList(t);
  }
  return e;
}
constexpr uint32_t kN5OracleBpp = 8;  // RGBA16F (the HDR target O-SEFT compares)
}  // namespace

#include "cxcone.h"
struct Gta4NativeGraphicsSystem::N5State {
  cxcone::Window cxw;
  std::vector<uint32_t> cxpacked;
  bool cxstop=false;
  // ---- latch ----
  uint32_t latched_frame = UINT32_MAX;
  uint64_t latch_count = 0;
  uint32_t cvar = 0, bits = 0, oracle = 0, neg = 0;
  uint32_t tripped = 0, failed = 0;
  std::array<uint32_t, quest_n5::kRfCount> refused{};
  uint32_t last_logged = 0;
  quest_nfg::NfgTrip trip;  // N5's own trip instance
  const ui::vulkan::VulkanDevice* device = nullptr;
  // ---- the dry run (16): the plan of this frame ----
  uint32_t plan_frame = UINT32_MAX;
  quest_n5::N5Plan plan;
  std::vector<quest_n5::N5Cmd> cmds;
  std::vector<const NativeCommand*> cmd_ptrs;  // the commands the plan indexes (PrepareFrameTextures' order)
  // the frame's list + pair facts (taken from the worker, or the recorder's walk) and the self-check's walk;
  // kept: no allocation per frame once warm
  quest_n5::N5IncFrame inc, walk;
  uint32_t wk_distrust = 0, wk_chk_ctr = 0, wk_logged = 0;
  std::array<uint32_t, quest_n5::kN5PlanHistBins> plan_hist{};  // (window) plan_us in 10 us bins: plan_p90
  // ---- O-SEFT (128 / 256) ----
  struct Oracle {
    uint32_t counter = 0;
    bool frame = false;                  // this frame samples its sun draw
    const NativeCommand* cmd = nullptr;  // the sample
    enum class Phase : uint8_t { kIdle, kSeeded, kDone } phase = Phase::kIdle;
    NativeRenderingTarget target{};
    NativeSurfaceImage* color = nullptr;
    NativeSurfaceImage* depth = nullptr;
    uint32_t w = 0, h = 0;
    nd_dr::Image twin{}, dtwin{};
    NativeUploadBuffer buffer{};
    bool coherent = true;
    VkDeviceSize part = 0;
    // The pipeline facts of the sample's lookups (N5CapturePipeline): A = the real draw, B = the replay. found: the
    // bound VkPipeline is in native_pipelines_ (its key read back); facts: N5SeftFactsVerdict at B.
    struct Facts {
      bool seen = false, found = false;
      NativePipelineKey key{};
    } fa, fb;
    uint8_t facts = 0, rb_facts = 0;
    // the pending readback
    bool pending = false, late = false, rb_late = false;
    uint32_t slot = 0, rb_frame = 0, eyes = 0, neg = 0;
    uint64_t latch = 0, ps_hash = 0;
  } o;
  // ---- counters (cumulative; the 5 s line prints window deltas) ----
  struct Counters {
    uint64_t frames = 0, seft_frames = 0, seft_keys = 0, seft_draws = 0;
    uint64_t dry_frames = 0, plans = 0, plan_ns = 0, walk_ns = 0;
    uint64_t pairs = 0, segs = 0, segs_live = 0, lamps_native = 0, lamps_title = 0, l_draws = 0;
    std::array<uint64_t, quest_n5::kWhyCount> why{};
    uint64_t rec_checked = 0, g7_unsourced = 0, g7_n = 0;
    // the n5 line's g7h= (point pairs by the ratio s / r_eff, n5_plan.h N5G7HistBin), g7cone= (cone pairs reaching
    // G7) and g7x= (the pairs by what the ENFORCED rule decides, n5_plan.h N5G7Why - with gta4_quest_n5_g7 0 what it
    // would decide); g7x_ins_n / g7x_ins_sum: pairs with a sourced insphere and its sum (the line's ins=avg)
    std::array<uint64_t, quest_n5::kN5G7HistBins> g7h{};
    uint64_t g7cone = 0;
    std::array<uint64_t, quest_n5::kG7WhyCount> g7x{};
    uint64_t g7x_ins_n = 0;
    double g7x_ins_sum = 0.0;
    uint64_t g7_hull_built = 0;  // N5HullOf cache misses in N5WalkEnd (hulls built; the line's g7hb=)
    uint64_t split_sc = 0;  // admitted neighbours split by a scissor change (n5_plan.h N5AdmitFrame)
    uint64_t carrier_frames = 0, carrier_multi = 0, no_carrier = 0, latched_frames = 0;
    uint64_t gpu_n = 0, trips = 0;
    double gpu_sum = 0.0;
    quest_n5::N5Tally seft;  // O-SEFT verdicts (PASS / FAIL / CONTROL_OK / CONTROL_BLIND / INVALID, per eye)
    uint64_t or_samples = 0, or_skips = 0;
    uint64_t seft_impure = 0;  // sun-family lookups S-EFT refused: the module pair is not pure (N5SeftPureVariant)
    // L (quest/n5/n5_l.inc)
    uint64_t l_frames = 0, l_chunks = 0, l_rec = 0, l_lamps = 0, l_title = 0, l_skipped = 0, l_stamped = 0;
    uint64_t l_missed = 0, l_rec_failed = 0, l_bind_failed = 0, l_arena_failed = 0, l_pipes = 0, l_pipe_failed = 0;
    uint64_t l_skip_mismatch = 0;  // (a planned skip whose command pointer differs: never skipped; must stay 0)
    uint64_t l_list_ns = 0, l_tiles_set = 0, l_tiles_eye = 0, l_tiles_lists = 0;
    uint64_t l_or_samples = 0, l_or_skips = 0;
    // the packing attempts (l_list_ns over all of them), the re-record cost (N5LAlloc .. NdDrRestoreHooks), the
    // z-bins per list (used / off by the sign check / off by the range), the chunk cap, the whole-chunk pointer
    // check, refusals under foveation / temporal / the carrier's depth range, the chunk next to O-N5's V, the N5
    // draws by their pipeline key's colour mask, a re-record whose draw went without the N5 set
    uint64_t l_list_n = 0, l_rec_ns = 0, l_rec_n = 0;
    uint64_t l_bins_used = 0, l_bins_off = 0, l_bins_range = 0, l_bins_neg = 0;
    uint64_t l_chunk_cap = 0, l_range_mismatch = 0, l_vrs = 0, l_temporal = 0, l_depth_range = 0, l_or_adjacent = 0;
    uint64_t l_or_vrs = 0;  // O-N5 samples not armed: the eye depth scopes may be foveated (A6)
    uint64_t l_mask_rgb = 0, l_mask_other = 0, l_unbound = 0;
    // (kRfMat retired) L's native chunks by the frame's N2-MAT state: live = 806's readers sample MAT this frame
    // (renamed, installed, the slot audit held), dual = MAT latched but this frame not renamed (warming / no_x6 / twin
    // / a refused or audit-fallback frame: 806 as today); MAT off counts in neither (the evidence the device runs need:
    // an L run on gta4_quest_n2 5 must show live > 0); live / dual count only chunks whose list reads carrier stage 5
    // (806); nos5 = MAT latched, a ps4-only list that never samples 806
    uint64_t l_mat_live = 0, l_mat_dual = 0, l_mat_nos5 = 0;
    // (O-N5 V zero) the n5 line's vz=: V samples that never ran (any reason: a V skip, the frame exit), re-records
    // refused for a zero-area effective scissor (live + V: n5_list.h N5EffectiveScissor), V draws whose N5 pipeline was
    // created by that very lookup, the sentinel per compared eye (ok / miss / off / unseen) and the fence-time checks
    // that failed (V's list / VS bank / shared block bytes in the arena, the carrier's stage 4 / 5 page slots); miss,
    // list, vs, sh, slot and drop are must-zero
    uint64_t l_v_drop = 0, l_zsc = 0, l_v_fresh = 0;
    uint64_t l_sent_ok = 0, l_sent_miss = 0, l_sent_off = 0, l_sent_unseen = 0;
    uint64_t l_v_list_bad = 0, l_v_vs_bad = 0, l_v_sh_bad = 0, l_v_slot_bad = 0;
    quest_n5::N5LTally l_tally;  // O-N5 verdicts per eye
    // (session-0 fixes) the plan's cost split (build = the command walk + the pair verdicts and footprints; the scan
    // = plan_ns - build_ns) and the compact entries scanned; register reads by source (ring = the worker ring; bank[]
    // = quest_n5::N5BankSrc: [0] a fallback to MaterializeView, materialized, lean host, delta chain, zero base); the
    // spatial latch (sources with a known / unknown footprint, pairs spared); the footprints (known /
    // unbounded: a corner behind the eye / registers unread); the fam refusals by family (ps4, ps5, ps6, ps9, other);
    // clip low by mesh kind
    uint64_t build_ns = 0, cmds_scanned = 0;
    uint64_t bank_ring = 0;
    std::array<uint64_t, quest_n5::kN5BankSrcCount> bank{};
    uint64_t latch_src_known = 0, latch_src_unknown = 0, latch_spared = 0;
    uint64_t fp_known = 0, fp_unbounded = 0, fp_unread = 0;
    std::array<uint64_t, 5> fam_split{};
    uint64_t low_cone = 0, low_point = 0;
    // high_ok pairs the strict rule made residue sources / refused with why clip (0 with clip_high 1)
    uint64_t clip_high_src = 0, clip_high_why = 0;
    // pairs by the point-lamp k their clip class used (n5_plan.h N5KMode: none / loose = clip_k >= 2 / tight / unv = a
    // stream not checkable, k 2 / bad = a stream out of the domain, clip unknown) and the class under the tight k
    // against the class under 2 where both exist (the facts' clip / clip_alt): pairs whose class differs, and the
    // transitions high_ok -> slab, low -> slab, low -> high_ok
    std::array<uint64_t, quest_n5::kN5KCount> kmode{};
    uint64_t k_flip = 0, k_hi2slab = 0, k_lo2slab = 0, k_lo2hi = 0;
    // l_depth_range counts the chunks drawn while the carrier's viewport does NOT map vs0's z = 0 to depth 0
    // (diagnostic: where a LESS test would have culled lamps; the N5 pipeline has no depth test, kN5LDepthTest;
    // earlier every such chunk was refused - on the device, all of them); l_sc_override: chunks drawn with their own
    // scissor (not the carrier's); hwhy: the lamps of chunks refused at the head (or capped) by reason - apart from
    // why[], which counts the plan + record-time verdicts only (sum(why) == lamps_title); raster: the record-time
    // raster refusals by their first refusing field (n5_plan.h N5RasterDiff)
    uint64_t l_sc_override = 0;
    std::array<uint64_t, quest_n5::kWhyCount> hwhy{};
    std::array<uint64_t, quest_n5::kRasterCount> raster{};
    // the worker's list: plans that used it, fallbacks to the recorder's walk by reason (n5.inc kN5WkFbNames),
    // self-check walks / mismatches, the pairs the worker judged / left to the plan (redo), its pair-facts time and its
    // whole per-frame time (sampled: every 64th command timed)
    uint64_t wk_used = 0, wk_chk = 0, wk_mis = 0, wk_facts_mis = 0, wk_pairs = 0, wk_redo = 0, wk_pair_ns = 0,
             wk_est_ns = 0;
    std::array<uint64_t, 6> wk_fb{};
  } c, w0;
  uint32_t low_logged = 0;  // "n5 clip-low" detail lines of the session
  // ---- L (n5:4; quest/n5/n5_l.inc) ----
  struct LChunk {
    size_t head = 0, tail = 0;      // command indices: the chunk's first mark, its last contribution
    uint32_t first = 0, count = 0;  // plan pairs [first, first + count)
    bool oracle = false;            // O-N5's sample of this frame
    std::array<int32_t, 4> scissor{};  // its members' window scissor (raw; equal across the chunk by the split)
  };
  // N5WalkEnd's record-time split of the live segments (n5_list.h N5SplitSegmentKeyed): plan pairs [first,
  // first + count), one scissor each - N5LBuildChunks turns them into this frame's chunks
  struct Split {
    uint32_t first = 0, count = 0;
    std::array<int32_t, 4> scissor{};
  };
  std::vector<Split> split;
  std::vector<quest_n5::N5Chunk> split_chunks;  // (N5AdmitFrame's output and scratch, kept: no allocation
  quest_n5::N5SplitScratch split_scratch;       //  per segment)
  // one-shot diagnostics (per N5 state, i.e. per process): the first record-time raster refusal, the first carrier
  // at a chunk head (its viewport depth mapping), the first chunk drawn with its own scissor, the first run of
  // admitted pairs split by a scissor change
  bool logged_raster = false, logged_carrier = false, logged_scissor = false, logged_split_sc = false;
  // (diagnostics only) a re-record's bind facts (N5BindUbo / N5Pipeline / N5RecordCarrier): the N5 set and the arena it
  // was written for (written = vkUpdateDescriptorSets ran at this bind), the dynamic offsets and mappings of the VS
  // bank / list / shared block (hashed only for V: `hash`), the shared block's per-stage texture / sampler indices,
  // fragment scale and RT0 colour output, the pipeline (fresh = created by this lookup), the effective scissor
  struct BindFacts {
    bool valid = false, written = false, hashed = false, fresh = false;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkBuffer arena = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    uint64_t vs_off = 0, list_off = 0, sh_off = 0, vs_hash = 0, sh_hash = 0;
    const uint8_t* vs_map = nullptr;
    const uint8_t* list_map = nullptr;
    const uint8_t* sh_map = nullptr;
    std::array<uint32_t, 6> tex{}, smp{};
    std::array<uint32_t, 2> frag_scale{};
    std::array<uint32_t, 4> color_out{};
    quest_n5::N5PxRect sc{};
  };
  // the carrier's stage 4 / 5 bindings as the record sees them: its descriptor page, the slot indices, the slots'
  // view / generation, the views its prepared bindings sample (quest_sampled_views), the real D/S surface's views
  // (stage 4 should be the scene depth N5 exits on at 0)
  struct StageFacts {
    bool valid = false;
    const NativeCommand* carrier = nullptr;
    size_t carrier_ix = SIZE_MAX;
    uint32_t type = 0, page = UINT32_MAX, failed_mask = 0;
    uint64_t binding_id = 0, epoch = 0;
    std::array<uint32_t, 2> idx{UINT32_MAX, UINT32_MAX};
    std::array<bool, 2> read{};  // the slot existed in the page at V (only those are compared at the fence)
    std::array<uint64_t, 2> gen{}, slot_view{}, sampled{};
    uint64_t depth_view = 0, depth_sampled = 0;
  };
  struct LOracle {
    // V zero: the chunk-time copies (at the head), V's own (at V; swapped into rb_* for the fence), V's list copy
    // with the sentinel (vlist: what the arena holds at the bind), the sentinel px, V's command index; one reference
    // line per process (the first lit PASS sample) and the logged l-vzero samples (capped)
    StageFacts ct_stage{}, v_stage{}, rb_v_stage{}, rb_ct_stage{};
    BindFacts v_bind{}, rb_v_bind{};
    std::vector<uint32_t> vlist, rb_vlist;
    int32_t sent_x = -1, sent_y = -1, rb_sent_x = -1, rb_sent_y = -1;
    bool sent_armed = false, rb_sent_armed = false;
    size_t v_cmd = SIZE_MAX, rb_v_cmd = SIZE_MAX;
    std::array<int32_t, 4> ct_scissor{}, rb_ct_scissor{};
    bool vz_ref_logged = false;
    uint32_t vz_logged = 0;
    // the sample being taken
    bool armed_v = false, seeded = false;
    size_t chunk = SIZE_MAX, v_after = SIZE_MAX;
    uint32_t control = 0, lamps = 0;
    uint8_t mat = 0;  // the sample frame's N2-MAT state at the head: 0 off, 1 live (renamed), 2 dual, 3 nos5
    bool reads_s5 = true;  // the sample chunk's list reads carrier stage 5 (c9 is VACUOUS without it)
    std::vector<uint32_t> list;  // the chunk's packed list (built at the head, drawn at V)
    NativeRenderingTarget target{};
    NativeSurfaceImage* color = nullptr;
    NativeSurfaceImage* depth = nullptr;
    uint32_t w = 0, h = 0;
    nd_dr::Image alt{}, before{}, dtwin{};
    // the compare objects (n5_cmp.comp)
    bool cmp_tried = false, cmp_ok = false;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 2> sets{};
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::array<VkImageView, 2> real_views{};  // the real 813 (colour), the real d810 (stencil aspect)
    NativeUploadBuffer result{};
    bool coherent = true;
    std::string right_note;
    // the pending readback
    bool pending = false;
    uint32_t slot = 0, eyes = 0, rb_frame = 0, rb_lamps = 0, rb_control = 0;
    uint8_t rb_mat = 0;  // the n5 l-sample line's mat=off|live|dual|nos5
    bool rb_s5 = true;
    uint64_t latch = 0;
    size_t rb_chunk = 0, rb_chunks = 0;  // (the sampled chunk rotates; logged)
    // (diagnostics only) the sample chunk's admitted pairs with their footprints / stencil state, taken at the head
    // (N5AtHead's stencil-pairs lambda; swapped into rb_st_* at V), the list's view (the eye shift) and the chunk's
    // scissor; "n5 l-stencil" lines logged this process (N5LOnSlotCompleted's stencil_log, capped)
    std::vector<quest_n5::N5StPair> st_pairs, rb_st_pairs;
    quest_n5::N5View st_view{}, rb_st_view{};
    std::array<int32_t, 4> st_scissor{}, rb_st_scissor{};
    // the chunk's command range [head, tail] (the title draws the stencil term covers) and its draws that are no
    // admitted pair's mark / contribution (count, the first 4 indices): suspects the pair lookup cannot see
    std::array<size_t, 2> st_range{}, rb_st_range{};
    uint32_t st_other = 0, rb_st_other = 0;
    std::array<uint32_t, 4> st_other_ix{}, rb_st_other_ix{};
    uint32_t st_logged = 0;
    // (diagnostics only) the D/S twin's depth bound to the compare per eye (binding 6) as V recorded it, the
    // readback's copy, and the "n5 l-cover" samples logged this process (N5LOnSlotCompleted's cover_log, capped)
    std::array<bool, 2> cov_depth{}, rb_cov_depth{};
    uint32_t cov_logged = 0;
    uint32_t ext_logged = 0;  // "n5 l-cover kind=extra" PASS samples logged this process (capped)
    uint32_t ext_fail_logged = 0;  // ... FAIL samples (own slots: the cap above is never spent on them)
    // the whole-lamp term: the chunk lamps given a px rect at V (n5_plan.h N5WholeLampRects; the compare's push flags
    // bits 8..15) and the readback's copy (the lamp words N5ParseCmp reads)
    uint32_t wl_n = 0, rb_wl_n = 0;
    // O-N5 on live B (gta4_quest_n5 512 + gta4_quest_n5_d 2 + bit 128): d = this sample is the D chunk's (V draws B
    // through N5AtHead's draw() into the twins - d_vcall: the call is V's, d_vwhy its result - then the block's title
    // commands d_title, the ones live B records in place, n5_plan.h N5DOracleTitleCmds); dt: the title commands' check
    // on the sample frame (n5_plan.h N5DTitleTrack: the next one the head hook expects, a pending one judged by the
    // scope it was recorded into, the first failure; each must be recorded into the sampled surfaces);
    // d_tt: the B scope's target at the head (live records the title pairs onto its surfaces); dmg: the control's
    // damage count (n5_list.h N5DOracleDamage); d_quads: V drew B as tile quads. rb_*: the readback's copies;
    // d_why_logged: the l-skip d-title lines with the failure's details (capped)
    bool d = false, d_vcall = false;
    uint8_t d_vwhy = 0;
    std::vector<uint32_t> d_title;
    quest_n5::N5DTitleTrack dt{};
    uint32_t d_why_logged = 0;
    // d_drop: the block's draws the record loop's drop rule never records (n5_plan.h N5DLiveDrop; V does not
    // re-record them, the head hook proves none reached it), d_drop_logged: the "n5 l-drop" lines (capped); d_ps_*:
    // gta4_native_skip_pixel_shaders as last parsed (N5DPsSkipParse, the record loop's parse)
    std::vector<uint32_t> d_drop;
    uint32_t d_drop_logged = 0;
    std::string d_ps_setting;
    std::vector<std::pair<uint64_t, uint64_t>> d_ps_skip;
    bool d_ps_parsed = false;
    NativeRenderingTarget d_tt{};
    uint32_t dmg = 0, d_quads = 0;
    bool rb_d = false;
    uint32_t rb_dmg = 0, rb_title = 0, rb_quads = 0;
    // T: a D sample's BEFORE twin becomes T = B0 + the block's title commands only, re-recorded at V over a second D/S
    // twin seeded at the head (dtwin_t; d_ttrec / rb_ttrec: the commands re-recorded into T), so the compare measures B
    // against the FAR pairs alone as L's does (lit / t4 / n5 / cov / lost / V zero); c2's choice away from the title
    // pairs' rects (av: B lamps whose rect meets one, c2fb: every lamp with a tile did - the biggest of all dropped);
    // the title commands of a FAILed sample named (rb_d_title); the first refused block command's type logged
    // (d_kind_logged, capped)
    nd_dr::Image dtwin_t{};
    uint32_t d_ttrec = 0, rb_ttrec = 0;
    bool d_c2fb = false, rb_c2fb = false;
    // c2's dropped lamp's exclusive px (n5_plan.h N5DExclusivePx, n5_list.h kN5DC2MinExcl; the avoid rule is gone:
    // av:0 on the line); N2: the per-eye occlusion queries around V's B draw and the two title re-records (n5_list.h
    // kN5DqQueries: [0, 1] B, [2, 3] ALT's title commands, [4, 5] T's, [6, 7] ALT0's; dq_mode = how each pair was
    // begun, rb_: the
    // readback's copy) - the right eye's T proven to hold the title commands (N5DTitleProof)
    uint64_t d_ex = 0, rb_ex = 0;
    // c2's dropped lamp: its list position (the compare's lamp words there: kd= t4 / n5) and whether it was isolated
    // in every eye (n5_plan.h N5DIsolatedLamps); va_ok: the host zeroed the va words (n5_list.h kCwVaT4 / kCwVaN4)
    // before the dispatch
    uint32_t d_c2pos = UINT32_MAX, rb_c2pos = UINT32_MAX;
    bool d_c2iso = false, rb_c2iso = false, va_ok = false, rb_va_ok = false;
    // the lamps c2 dropped with its lamp (its rect neighbours, n5_plan.h N5DC2Neighbours) and whether the compare's
    // probe ran on that lamp's rect (push flags bits 16..23)
    uint32_t d_c2nb = 0, rb_c2nb = 0;
    bool d_probe = false, rb_probe = false;
    uint8_t d_c2clear = 0, rb_c2clear = 0;  // (bit e: the dropped lamp's rect on eye e is known - not image-wide)
    // the undamaged twin of a D control sample (n5_list.h N5DR8Armed: r8, set at the seed): ALT0 and its D/S twin
    // seeded at the head beside ALT / dtwin; at V B is drawn UNDAMAGED into them first (d_vclean: N5AtHead's draw()
    // leaves the list as packed) and the block's title commands re-recorded (r8_rerec, must equal ALT's); then two
    // compares per eye on their own result words (kN5CmpR8Base: dm = ALT0 vs ALT, o0 = REF vs ALT0, both against T;
    // r8_sets: dm L, dm R, o0 L, o0 R). r8_why: why a control sample has no R8 (n5_list.h kN5R8Why*; 0 drawn), r8_eyes:
    // the eyes both R8 compares were dispatched on; rb_*: the readback's copies
    nd_dr::Image alt0{}, dtwin0{};
    bool r8 = false, d_vclean = false, rb_r8 = false;
    uint32_t cxmode=0, cxremoved=0, cxbase=0, cxtrial=0;
    uint32_t rb_cxmode=0, rb_cxremoved=0, rb_cxbase=0, rb_cxtrial=0;
    uint8_t r8_why = 0, rb_r8_why = 0, r8_eyes = 0, rb_r8_eyes = 0;
    uint32_t r8_rerec = 0, rb_r8_rerec = 0;
    std::array<VkDescriptorSet, 4> r8_sets{};
    // twin: the sample's twin self-check (gta4_quest_n5d_twin on an oracle sample, n5_list.h
    // N5DR8TwinArmed: ALT0 drawn as on a control sample, r8 set too); r8_armed: the sample's ALT0 was wanted at the
    // seed (a proving control or the self-check: r8w off otherwise)
    bool twin = false, rb_twin = false, r8_armed = false, rb_r8_armed = false;
    VkQueryPool dq_pool = VK_NULL_HANDLE;
    bool dq_tried = false;
    // (the fourth pair, ALT0's title commands - n5_list.h kN5DqAlt0)
    std::array<uint8_t, quest_n5::kN5DqPairs> dq_mode{}, rb_dq_mode{};
    std::vector<uint32_t> rb_d_title;
    uint32_t d_kind_logged = 0, d_fail_logged = 0;
    // (O-N5 on the XL class; diagnostics only) the sample's list coverage at V (n5_list.h N5DXlCoverOf on the list
    // as packed, before a control's damage; invalid: no list) and the readback's
    // copy: the l-sample line's xl= (XL lists only) and the n5d-xl line's or= group
    quest_n5::N5DXlCov d_xl{}, rb_xl{};
    // the sample's c3 XL variant (gta4_quest_n5_neg_xl at the head, c3 only; 0 off)
    uint32_t neg_xl = 0;
    // the px V's B draw can land on (n5_list.h N5DXlReach), set by draw() with d_xl; the variant damages there
    quest_n5::N5PxRect d_reach{};
  };
  struct LState {
    uint32_t frame = UINT32_MAX, frame_live = UINT32_MAX;
    std::vector<LChunk> chunks;
    size_t next = 0;
    std::vector<uint8_t> skip;  // per command index: a draw of a chunk drawn natively (not recorded)
    size_t skip_until = 0;
    const NativeCommand* carrier = nullptr;
    NativeRenderingTarget carrier_target{};
    bool carrier_seen = false;
    bool zero_depth = true;  // the carrier's viewport maps vs0's z = 0 to depth 0 (diagnostic only: the N5 pipeline
                             // has no depth test, n5_plan.h kN5LDepthTest)
    uint32_t oracle_counter = 0;
    size_t v_at = SIZE_MAX;           // the command index whose loop top ran O-N5's V this frame
    std::vector<uint32_t> words;      // the packed list (kN5UsedVec4 x 4; kept: no allocation per chunk)
    std::vector<quest_n5::N5LampSrc> src;  // the chunk's lamps (kept)
    quest_n5::N5View pack_view{};          // the last N5LPack's view (O-N5's stencil diagnostics read it)
    // limits (N5LLimits, once)
    bool limits_checked = false, ubo_ok = false, subgroup_ok = false;
    uint32_t max_ubo_range = 0;
    VkDeviceSize min_ubo_align = 0;
    // the N5 set-2 descriptor per frame slot, the module
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, NativeFrameContextRing::kSlotCount> sets{};
    std::array<VkBuffer, NativeFrameContextRing::kSlotCount> set_buffers{};
    VkShaderModule module = VK_NULL_HANDLE;
    bool module_tried = false;
    // (S2) D's B module (n5_lamps_d.frag; in L's module slot during B's re-record), its subgroup vote op and the 64
    // KiB UBO range (N5LLimits), the binding-1 range each slot's set was written with (N5BindUbo)
    VkShaderModule d_module = VK_NULL_HANDLE;
    bool d_module_tried = false, vote_ok = false, d_ubo_ok = false;
    // d_module_diag: d_module is the bdiag 2 build (kN5LampsDDiagFsSpv) - chosen when the module is made (the first B
    // draw of the process: gta4_quest_n5d_bdiag 2 then); the shipped S2 module (kN5LampsDFsSpv) keeps main's bytes. A
    // later bdiag that disagrees refuses `module` (a relaunch picks the other)
    bool d_module_diag = false;
    // d_module_xl: d_module is the XL build (n5_xl_shaders_spv.h) - chosen by the class of the process's first B list;
    // a list of the other class refuses `module` (a relaunch picks the other)
    bool d_module_xl = false;
    std::array<VkDeviceSize, NativeFrameContextRing::kSlotCount> set_ranges{};
    // (S3) the tile quads: their modules (n5_lamps_dq.vert / .frag; q_fs_diag the bdiag 2 build), the pipelines on
    // nd_pipeline_layout_ (one per depth / stencil format and fragment build, at most kQPipes - a full cache refuses
    // `quad` instead of compiling again; a failed one stays failed), the per-slot sets on nd_ubo_set_layout_ (binding 0
    // the quad block, 1 the list, 2 the shared block; rewritten when the slot's arena buffer changes), and the carrier
    // re-record's capture of its shared block offset (N5BindUbo, q_capture)
    VkShaderModule q_vs = VK_NULL_HANDLE, q_fs = VK_NULL_HANDLE, q_fs_diag = VK_NULL_HANDLE;
    bool q_modules_tried = false, q_diag_tried = false;
    struct QPipe {
      VkFormat ds = VK_FORMAT_UNDEFINED;
      bool diag = false, failed = false, used = false;
      VkPipeline pipe = VK_NULL_HANDLE;
    };
    static constexpr size_t kQPipes = 4;
    std::array<QPipe, kQPipes> q_pipes{};
    VkDescriptorPool q_pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, NativeFrameContextRing::kSlotCount> q_sets{};
    std::array<VkBuffer, NativeFrameContextRing::kSlotCount> q_set_buffers{};
    bool q_capture = false, q_shared_ok = false;
    VkDeviceSize q_shared_off = 0;
    uint32_t q_subpx_bits = 0;  // (the device's subPixelPrecisionBits for N5DCarrierCoverOf; 0 = not read yet)
    std::vector<uint16_t> q_tiles;
    std::vector<uint32_t> q_words;
    uint64_t identity = 0;
    // (BAKE pilot, quest/bake/bake_field.h + bake_draw.inc; gta4_quest_bake) the field draw's objects: the field's SSBO
    // (uploaded once), the set layout (binding 0 the bake block, 1 the shared block - dynamic UBOs in the slot's arena -,
    // 2 the field SSBO) and the pipeline layout = the draw layout's sets 0..1 + it, same push range (a stereo-tape draw
    // layout: quest_stereo::SetExtraDrawLayout), the modules, one pipeline per depth / stencil format (kQPipes, a failed
    // one stays failed), the per-slot sets (rewritten when the slot's arena buffer changes)
    bool bk_objects_tried = false, bk_objects_ok = false;
    // (BAKE city, quest/bake/bake_city.h) the two image buffers (host-visible, mapped; made at the first bake frame by
    // n5.inc, filled by the streamer's worker - only the one no frame in flight reads), their size, and per slot the
    // image buffer its set's binding 2 holds; the snapshot generation whose buffer range was flushed last
    bool bk_city_tried = false;
    std::array<NativeUploadBuffer, 2> bk_city{};
    size_t bk_city_bytes = 0;
    std::array<VkBuffer, NativeFrameContextRing::kSlotCount> bk_set_field{};
    uint64_t bk_flushed_gen = 0;
    VkDescriptorSetLayout bk_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout bk_layout = VK_NULL_HANDLE;
    VkShaderModule bk_vs = VK_NULL_HANDLE, bk_fs = VK_NULL_HANDLE;
    std::array<QPipe, kQPipes> bk_pipes{};
    VkDescriptorPool bk_pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, NativeFrameContextRing::kSlotCount> bk_sets{};
    std::array<VkBuffer, NativeFrameContextRing::kSlotCount> bk_set_buffers{};
    // the last re-record's bind facts (N5BindUbo / N5Pipeline fill `bind` while rec_facts is set; V asks for the
    // hashes with rec_hash), the last LIVE chunk's copy (frame, chunk), printed next to V's on an l-vzero line
    bool rec_facts = false, rec_hash = false;
    BindFacts bind{}, live_bind{};
    StageFacts live_stage{};
    uint32_t live_frame = UINT32_MAX;
    LOracle lo;
  } l;
  double gpu_max = 0.0, g7_min = 1e30, g7_sum = 0.0;
  uint64_t plan_ns_max = 0, l_list_max_ns = 0, l_rec_max_ns = 0;
  uint64_t plan_last_ns = 0;  // the last N5PlanFrame's time (D's cpu_us adds it)
  uint64_t build_ns_max = 0;  // the window's longest command walk + pair verdicts (plan_split build_max)
  uint32_t max_segs = 2;      // the live segment cap the last plan used (gta4_quest_n5_segs, clamped)
  uint32_t clip_high = 0;     // gta4_quest_n5_clip_high the last plan used (0 strict, 1 the control's rule)
  double clip_k = 2.0;        // the point-lamp k snapshot of the last plan (N5IncFrame::point_k)
  uint32_t g7_enforce = 2;    // gta4_quest_n5_g7 the last N5WalkEnd used (2: none ran yet - the line prints the
                              // cvar's value then)
  double g7_ins_min = 0.0;    // the window's smallest sourced insphere (0: none)
  std::array<uint64_t, quest_n5::kClipCount> clip{};  // the dry run's pair clip classes (window)
  std::array<uint64_t, quest_n5::kStCount> state{};   // ... and state verdicts (window)
  // ---- (S0) D: the dry plan (gta4_quest_n5 512, gta4_quest_n5_d 0 / 1; n5.inc N5WalkEnd, N5Log) ----
  struct DState {
    quest_n5::N5DAcc acc;                     // the window of the n5d-plan line (reset by N5Log)
    quest_n5::N5DPlan plan;                   // this frame's plan (kept: no allocation per frame once warm)
    quest_n5::N5DFrameFacts facts;
    std::vector<quest_n5::N5DLampIn> lamps;   // per plan pair: the contribution's VS c208..c219, the mark's c8..c11
    std::vector<uint8_t> scratch;
    std::vector<uint32_t> words;              // the packed list v2 (kN5DListWords; never uploaded in S0)
    // the carrier's RT0 (the HDR target) -> its surface's physical size (looked up every frame)
    uint32_t rt_handle = 0, rt_lw = 0, rt_lh = 0, rt_w = 0, rt_h = 0;
    uint64_t rt_miss = 0;                     // frames whose lookup found no surface (refused `view`)
    // the dump (gta4_quest_n5_dump N): the D frames counted, the last dump's time; the dumped frame's pair inputs,
    // logged kDumpLinesPerFrame per frame (dq_next: the next one; a dump due while draining is skipped)
    uint64_t dump_ctr = 0, dump_last_ns = 0, dumps = 0, dump_skip = 0;
    static constexpr uint32_t kDumpLinesPerFrame = 16;
    struct DumpPair {
      quest_n5::N5Pair pr;
      quest_n5::N5DLampIn l;
      float m208[24] = {};
      quest_n5::N5DPairOut o;
    };
    std::vector<DumpPair> dq;
    size_t dq_next = 0;
    uint32_t dq_frame = 0;
    bool caps_logged = false;                 // the one-off "n5d caps" line
    uint32_t caps_wait = 0;
    // (S1) the live arm's chunk of this frame (n5_l.inc N5LBuildChunks in D mode): its role skip (the NEAR pairs' marks
    // + contributions under nearx), armed at its head's loop top (N5AtCommand) - the record loop's side in n5_plan.h
    // N5DRun, the same code the host test runs
    quest_n5::N5DRun run;
    // the light-trace variants (an env setting behind a function-local static) read at the build, not in N5AtCommand:
    // a call that may throw there makes RecordNativeFrame's call site an invoke (PGO obj)
    bool lt_variant = false;
    // (S2) live B: this frame's B list (`words`, packed after the record-time demotion; b_bytes the used part, 0 = no
    // list: an empty B chunk), the B draw's window scissor (logical; b_sc_ok) and its view (the plan's eye size and
    // right-eye shift, checked again at the head), the frame's lazy-fetch admission, the carrier's sun stencil, the
    // record-time scratch (demote reasons / scissor keys per pair, the relist's)
    uint32_t b_bytes = 0;
    std::array<int32_t, 4> b_sc{};
    // (BAKE pilot, quest/bake/bake_draw.inc) the field draw's window scissor (logical): the union of the baked pairs'
    // contribution scissors this frame (bk_sc_ok: at least one baked pair). NOT b_sc: that is the LISTED lamps' tile
    // rect - the BK3 b1 field draw lit only that rect, every baked lamp's light outside it was lost
    std::array<int32_t, 4> bk_sc{};
    bool bk_sc_ok = false;
    // (BAKE city) this frame's snapshot of the streamed field set (n5.inc N5WalkEnd -> bake_draw.inc), the matched
    // pairs' emitted / baked intensity ratios and their median (the frame gain)
    std::shared_ptr<const quest_bake::CitySnap> bk_snap;
    std::vector<float> bk_ratios;
    float bk_wgain = 1.0f;
    bool b_sc_ok = false, b_stencil = false;
    uint8_t b_adm = quest_n5::kDaEager;
    uint32_t b_w = 0, b_h = 0;
    float b_o[2] = {0.0f, 0.0f};
    bool b_right = false;
    std::vector<uint8_t> b_demote;
    std::vector<uint64_t> b_keys;
    std::vector<quest_n5::N5DListLamp> b_ll;
    std::vector<uint32_t> b_pair;
    // the walk end's B block cost (ns; rec_us adds it to the head's), its chunk empty because the listed tiles miss the
    // window scissor, and the eye re-plan at the head: the walk end's D input, the re-plan's plan and scratch
    uint64_t b_walk_ns = 0;
    bool b_sc_empty = false;
    quest_n5::N5DIn b_din;
    quest_n5::N5DPlan b_rp;
    std::vector<uint8_t> b_dem2;
    // (S3) this frame's B draw form and diagnostic arm (gta4_quest_n5d_quads / gta4_quest_n5d_bdiag, read once at the
    // walk end: the head draws what the walk end latched)
    uint32_t b_quads = 0, b_diag = 0;
    // (LAMPVOL) the lever's modes (gta4_quest_lamp_vol / _max, the properties debug.gta4.lampvol / lampmax winning when
    // set: lv_prop / lm_prop -1 = unset, re-read every 64th walk end - lv_ctr), and K2's kept ids of the last two frames
    // (lm_keep[lm_cur]: the previous frame's, the head's eye re-plan reads it through b_din.keep_prev; the walk end
    // writes the other one, then flips). k1_dof: gta4_quest_dof read with them (-1 unread: K1's dof gate);
    // p12_mode: the oracle mode K1Allowed takes - always quest_ps12::kModeOff here (the oracle is not ported)
    int32_t lv_prop = -1, lm_prop = -1;
    bool lv_ab = false, lm_ab = false;  // (q3s A/B) the property was "ab:<v>": v only in phase 1 (quest/xr/q3s_ab.h)
    int32_t p12_mode = quest_ps12::kModeOff;
    int32_t k1_dof = -1;
    uint32_t lv_ctr = 0;
    std::vector<uint64_t> lm_keep[2];
    uint32_t lm_cur = 0;
  } d;
  bool d_live = false;     // (S1) D's live arm latched this frame (N5LatchOut::d_live)
  uint32_t d_ceiling = 0;  // ... and its arm (kN5DCeilNearx / Nearc / Nearm)
  bool d_b = false;        // (S2) ... live B (gta4_quest_n5_d 2)
  // kN5L while D's live arm is latched: `bits` above then CARRIES kN5L (the lamp block's chunk is owned by L's
  // record-loop machinery - n5_l_frame_ - so N5FrameStart keeps it with main's own test, unchanged code inlined into
  // RecordNativeFrame: PGO obj). Every reader that means L itself reads LBits() (L is refused while D's live arm is
  // latched, so bits & ~d_lbit are exactly the latched bits; the n5 line / trip / refusal text use them).
  uint32_t d_lbit = 0;
  uint32_t LBits() const { return bits & ~d_lbit; }
};

// ---------------------------------------------------------------------------------------------- inputs ----
// NfgPlanFrame (ceiling 131072 / 262144, census): lampsx's families and the emissive list.
void Gta4NativeGraphicsSystem::N5CeilIn(uint32_t* families, const uint64_t** list, uint32_t* count) {
  N5EmisList& e = N5Emis();
  *families = REXCVAR_GET(gta4_quest_n5_ceil_fam);
  *list = e.list.empty() ? nullptr : e.list.data();
  *count = uint32_t(e.list.size());
}
uint32_t Gta4NativeGraphicsSystem::N5EmisCount() { return uint32_t(N5Emis().list.size()); }
uint32_t Gta4NativeGraphicsSystem::N5CeilFam() const { return REXCVAR_GET(gta4_quest_n5_ceil_fam); }

// ------------------------------------------------------------------------------------------------- latch ----
// NfgLatch (PrepareFrameTextures, else RecordNativeFrame's start), once per present, after N2Latch.
void Gta4NativeGraphicsSystem::N5Latch(uint32_t submitted_frame) {
  const uint32_t cvar = REXCVAR_GET(gta4_quest_n5);
  if (!n5_) [[likely]] {
    if (!cvar) {
      n5_bits_ = 0;
      n5_seft_ = n5_dry_frame_ = false;
      n5_wk_want_.store(false, std::memory_order_relaxed);
      return;
    }
    n5_ = std::make_shared<N5State>();
  }
  N5State& s = *n5_;
  if (s.latched_frame == submitted_frame) return;
  s.latched_frame = submitted_frame;
  ++s.latch_count;
  ++s.c.frames;
  if (cvar != s.cvar) {
    NfgLog(fmt::format("n5 gta4_quest_n5 {:#x} ({}) -> {:#x} ({})", s.cvar, quest_n5::N5BitsText(s.cvar), cvar,
                       quest_n5::N5BitsText(cvar)));
    if (!s.cvar) N5WindowReset();  // (an off period must not leak into the first armed window)
    s.cvar = cvar;
    s.tripped = s.failed = 0;
    s.trip.Reset();
  }
  s.oracle = REXCVAR_GET(gta4_quest_n5_oracle);
  s.neg = REXCVAR_GET(gta4_quest_n5_neg);
  quest_n5::N5LatchIn in;
  in.cvar = cvar;
  // Hot modes. 1 and 3 sample existing O-N5 ALT0 / ALT, never put a damaged list on the display.
  // Do not change s.cvar, s.failed or s.tripped when switching the experiment.
  char cxprop[PROP_VALUE_MAX]={};
  uint32_t cx=0;
  if (__system_property_get("debug.gta4.cxcone",cxprop)==1 && cxprop[0]>='1' && cxprop[0]<='3' &&
      cvar==quest_n5::kN5D && !s.oracle && !s.neg && REXCVAR_GET(gta4_quest_n5_d)==2)
    cx=uint32_t(cxprop[0]-'0');
  if (s.cxw.mode!=cx) {
    NfgLog(fmt::format("CXCON switch {} -> {} cvar={} d={} ext_oracle={} ext_neg={} stop={}",
                       s.cxw.mode,cx,cvar,REXCVAR_GET(gta4_quest_n5_d),s.oracle,s.neg,s.cxstop?1:0));
    s.cxw={}; s.cxw.mode=cx;
  }
  ++s.cxw.frames;
  if (cx==1 || cx==3) {
    in.cvar |= quest_n5::kN5Oracle;
    s.oracle=30;
    if (cx==3) {in.cvar|=quest_n5::kN5Neg;s.neg=quest_n5::kCtlTileHole;}
  }
  in.ceiling = nfg_ ? quest_nfg::CeilDirty(nfg_->want) : 0u;  // (a clean ceiling keeps N5)
  in.timestamps = !(cvar & quest_n5::kN5Work) || (nfg_ && NfgTripInit());
  in.tripped = s.tripped;
  in.failed = s.failed;
  in.la = REXCVAR_GET(gta4_quest_nd_marks) != 0 || REXCVAR_GET(gta4_quest_nd_light_earlyout) != 0;
  in.d5 = (REXCVAR_GET(gta4_quest_nd_chain) & kNdR3ChainD5) != 0;
  in.mat = (n2_bits_ & quest_n2::kN2Mat) != 0;
  // (S0) D's mode, read only with bit 512 (the N5-off path reads gta4_quest_n5 alone): 0 / 1 = the dry plan
  if (cvar & quest_n5::kN5D) in.d_mode = std::max<uint32_t>(REXCVAR_GET(gta4_quest_n5_d), 1u);
  // (S1) D's ceiling arm, read only with 512 (1 = nearx, 3 = nearc / 4 = nearm: GPU work - the frame bracket's
  // timestamps, the trip)
  if (cvar & quest_n5::kN5D) in.d_ceiling = REXCVAR_GET(gta4_quest_n5d_ceiling);
  // (S2) live B: GPU work as the ceiling arms
  const bool d_b_asked = (cvar & quest_n5::kN5D) && in.d_mode == quest_n5::kN5DModeB;
  if ((quest_n5::N5DCeilLive(in.d_ceiling) || d_b_asked) && !(cvar & quest_n5::kN5Work))
    in.timestamps = nfg_ && NfgTripInit();
  in.stereo_ok = true;
  if (d_b_asked) {
    // (S2) live B: L's limits (the set-2 UBO layout, the range of the D list's 64 KiB: d_ubo_ok), the D module's
    // header, the fragment subgroup basic + vote + arithmetic ops (n5_lamps_d.glsl: subgroupAllEqual / subgroupMin),
    // the stereo shift pair as L
    N5LLimits();
    in.d_ubo_ok = s.l.d_ubo_ok;
    in.d_shader_ok = ::quest_nd::kN5ShadersSpvValid && s.l.subgroup_ok && s.l.vote_ok;
    float blk[12];
    if (quest_stereo::N5EyeRightBlock(blk) && (blk[4] != 0.0f || blk[8] != 0.0f)) in.stereo_ok = blk[4] == blk[8];
  }
  if (cvar & quest_n5::kN5L) {
    // L (steps 3-5): the set-2 UBO layout / range / alignment, the fragment subgroup ops, the SPIR-V header; the eye
    // block: with a right eye the VS and PS camera shifts must both be the ipd (debug.gta4.stereo_cam 3) - the module
    // computes c15e = c15 + c12 k from the PS push, the tiles assume the VS clip offset
    N5LLimits();
    in.ubo_ok = s.l.ubo_ok;
    in.shader_ok = ::quest_nd::kN5ShadersSpvValid && s.l.subgroup_ok;
    float blk[12];
    if (quest_stereo::N5EyeRightBlock(blk) && (blk[4] != 0.0f || blk[8] != 0.0f)) in.stereo_ok = blk[4] == blk[8];
  }
  const quest_n5::N5LatchOut out = quest_n5::N5Latch(in);
  if (out.refused != s.refused) {
    std::string why;
    for (uint32_t r = 0; r < quest_n5::kRfCount; ++r)
      if (out.refused[r])
        why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_n5::kRefuseNames[r],
                           quest_n5::N5BitsText(out.refused[r]));
    NfgLog(fmt::format("n5 refused: [{}] -> bits {:#x} ({})", why.empty() ? "-" : why, out.bits,
                       quest_n5::N5BitsText(out.bits)));
    s.refused = out.refused;
  }
  // (S1) D's live arm: the member n5_bits_ carries kN5DLiveWork for N0's frame bracket (n5_plan.h);
  // s.bits carries kN5L (d_lbit: N5FrameStart keeps the D chunk; L readers use s.LBits())
  s.d_live = out.d_live;
  s.d_ceiling = out.d_live ? in.d_ceiling : 0u;
  s.d_b = out.d_b;
  s.d_lbit = out.d_live ? quest_n5::kN5L : 0u;
  s.bits = out.bits | s.d_lbit;
  if (!out.d_live) quest_n5::N5DRunRetire(s.d.run, s.d.acc);  // (a chunk of an arm no longer latched is never armed)
  // (S2) live B: the member also carries kN5L - its one kN5L reader is EnsureFrameConstantArenaCapacity's room for the
  // lamp lists (kN5MaxChunks + 1 lists of kN5ListBytes = 32 KiB and their shared blocks): the B list and its shared
  // block are allocated there (N5AtHead: one list reserves 2 x kN5ListBytes of the 17 x), never from the title draws'
  // conservative bound
  n5_bits_ = out.d_live ? out.bits | quest_n5::kN5DLiveWork | (out.d_b ? quest_n5::kN5L : 0u) : out.bits;
  // the worker builds the plan's list only while a plan reads it (N5PlanFrame's own test; N5WorkerSwap)
  n5_wk_want_.store((out.bits & (quest_n5::kN5Dry | quest_n5::kN5L | quest_n5::kN5D)) != 0, std::memory_order_relaxed);
  // S-EFT for this frame's pipeline lookups (the replay of O-SEFT's B clears it around its own lookups)
  n5_seft_ = (out.bits & quest_n5::kN5Seft) != 0;
  if (n5_seft_) ++s.c.seft_frames;
  if (!s.device) {
    auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    s.device = vp ? vp->vulkan_device() : nullptr;
  }
}
