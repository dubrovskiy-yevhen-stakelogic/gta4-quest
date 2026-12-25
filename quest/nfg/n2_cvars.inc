// N2 "Depth / stencil ownership": cvars, the latch, the state, N2-MAT (P1' + the 806 -> MAT rename + O-MAT-img), N2-HDR
// / N2-CLR (R3 C2 / C3 behind the n2 bits), N2-P2's dry-run plan, the GTA4NFG n2 line. Included by graphics_system.cpp
// inside rex::graphics::gta4_native after quest/nfg/n3_sh.inc (it reads NfgState's census / timestamps, NdR3State's
// known-clear table, R4's state). The pure
// part: quest/nfg/n2.h (host test quest/nfg/tests/n2_plan_test.cpp).
//
// DEFAULT 5 = HDR | MAT, both exact. HDR (4) needs no other cvar: it ORs C2 into nd_loads itself and turns nd_r3 on.
// MAT (1) latches with the shipped args (nd_chain 3 = no D5 bit / debt C, the paged indexed descriptor backend, the
// valid n2 SPIR-V, timestamps, no ceiling); it stays a dual write (no rename) until X6-MAT PASSed once per process and
// while MAT warms / waits for its twin. MAT no longer refuses N5 L (kRfMat retired, L runs on the default 5). CLR stays
// off. gta4_quest_n2 = 0 leaves every frame as before N2: the latch is one cvar read per present, every hook one byte /
// pointer test (n2_bits_, n2_mat_frame_, n2_mat_walk_, n2_mat_audit_, n2_clr_feed_, n2_clr_frame_, n2_).
//   gta4_quest_n2         (uint, hot reload; latched once per present by NfgLatch -> N2Latch, before NdR3LatchFrame)
//     1    MAT. Plan (PrepareFrameTextures, after NfgPlanFrame; quest_n2::N2MatDecide): exactly one packed alias 806
//          read this frame, swizzle 0x60A, a k_24_8 / k_24_8_FLOAT D32S8 1x source of its extent, every reader a D5
//          family PS (the proven 9-set, NdD5Proven: only .z read at the CTAB stage) binding it only at that stage
//          through a NEAREST / CLAMP sampler; MAT (R8_UNORM, eye size, twinned by the stereo tape) exists. Live
//          (MAT warm): prepared_texture_views_[806] = {MAT's {R,R,R,R} view, MAT's own descriptor lifetime} for the
//          whole walk (the D2 / D4 / BCR rename mechanism), the readers bypass the lean bindings (as D5's) so the bind
//          audit (bound == readers) is exact. Record (RecordPackedDepthAlias, after P1's source checks, before its
//          806 early-out): P1' = the same stencil view (D2's G view inside D2's window) -> MAT through
//          n2_mat_ps.glsl (Kind::kMatSnapshot), whenever P1's early-out predicate on MAT's own stamps says changed
//          (so a warm MAT is written exactly when and where today's P1 writes 806). The legacy P1 (quest_n2::
//          N2MatLegacy) runs exactly as today while MAT warms; on live frames only where P1' wrote a whole image (a
//          whole-eye frame, the prepare-time refresh outside the stereo frame), else 806 is stamped as P1 stamps it
//          with packed_source_image_lifetime = 0 (a later legacy P1 never early-outs on stale pixels). MAT is warm
//          after an in-frame whole-eye call on which P1' and P1 both wrote; any legacy frame (bit on, frame refused)
//          or MAT's re-creation cools it. No live rename before X6-MAT PASSed (N2X6Record: the readers' sampler / Bias
//          / RelaxedPrecision decode R8 {R,R,R,R} .z == RGBA8 .b, control s ^ 1; until then mat_why no_x6 = a
//          dual-write frame); MAT twinned like 806 (else kImage; fix: kTwin, a dual-write frame, until MAT's first
//          in-frame write twins it - the stereo layer twins lazily); the page-slot bind audit after the walk
//          (N2WalkEnd: every reader's slot at its CTAB stage holds MAT's lifetime and view; a miss records the frame
//          dual and latches MAT off); a restored 806's stale WINDOW is rewritten before the first reader
//          (quest_n2::N2StaleFixAt: at the first in-frame call, or at the frame start when a reader precedes every
//          in-frame refresh; inexact cases counted and MAT latched off).
//     2    P2 lazy: DRY RUN (quest_n2::N2P2PlanFrame counts p2_plan[would,..]); the live rename is not built (refused
//          not_built; section 8e "as built"). Track G step 4 G4-A: the readers of 807 the plan allows are
//          quest_n2::N2P2ReaderGate's (sun + light families at their albedo stage - ps14 stage 1, the others 0 -
//          through a POINT / CLAMP sampler: NEAREST min / mag / mip, CLAMP_TO_EDGE U / V, no anisotropy / compare /
//          unnormalized; the sampler is the one the walk binds, GetOrCreateSampler on the command's fetch + 807's
//          image, memoized per image lifetime + fetch); every refused reader's PS goes to p2_other= (frames per PS and
//          reason fam / stage / smp) and the failing sampler properties to p2_smp_bits= (OR: 1 min / mag, 2 mip, 4
//          aniso, 8 compare, 16 unnormalized, 32 U, 64 V not CLAMP_TO_EDGE, 128 no sampler / no image / record
//          mismatch, 256 a mip level other than 0 reachable). A handoff sourcing 807 after P2 (p2_other nops:handoff)
//          and any reader of 807 before P2 (pre) refuse the frame as `reader` too.
//   gta4_quest_n2_p2_live (uint, hot reload, default 0; G4-A): 1 asks for the live P2 rename (G4-B, NOT BUILT): read and
//          printed (p2_live=), bit 2 stays exactly today's dry run whatever it says.
//     4    HDR: R3 C2 - gta4_quest_clear_materialize and gta4_quest_nd_loads bit 1 for the frame (g_nd_r3_n2_loads;
//          the existing exact fold P13 -> the HDR scope's load-op CLEAR, its counters on the nd-r3/clears line).
//     8    CLR: R3 C3, built here (R3 had only the dry-run): a G-buffer-shaped scope's colour slot that would LOAD a
//          surface whose current content is a known full clear V (NdR3State::clears, fed by the resolve / explicit
//          clear notes while the bit is on) recorded this or the previous frame, on a windowed frame with no window
//          change (quest_n2::N2ClrDecide), takes load-op CLEAR(V) (QuestExactClearCopyValue exact) with no claim.
//     16 / 32  X2 copy-on-write / variant B: not built (refused not_built).
//     64   oracle sampling with gta4_quest_n2_oracle N. S806 = the CONTINUOUS shadow of today's 806:
//          while bits 1 + 64 are latched the legacy P1 runs into a twinned RGBA8 scratch on EVERY call of MAT's alias
//          (in-frame and prepare-time) with 806's own early-out on S806's own stamps, so S806 is today's 806 byte for
//          byte once an in-frame whole-eye call wrote it (synced). Every N-th frame (synced): renamed frames -
//          O-MAT-img (MAT.r vs S806.b in the window / whole eye) + the periphery (outside the window, every sampled
//          windowed frame); non-renamed frames with readers - the legacy check (the real 806 vs S806, all four codes,
//          whole image: the restore / stale-window path); O-CLR (the old LOAD path kept, the slot's surface compared
//          with V over the eye window). Both eyes; a right eye with no twin view while 806 is twinned is a FAIL
//          ("unavailable"). n2_cmp.comp; one sample pending at a time. A FAIL latches MAT (CLR) off.
//     128  negative controls with gta4_quest_n2_neg <id> (never in fps runs): 1 c1 s^0x80, 2 c2 s^0x08, 3 c3 3->2
//          (MAT written damaged on oracle frames: O-MAT-img must FAIL - they prove the compare sees MAT, not the
//          readers' classes), 4 c4 (MAT's right twin cleared before the compare: R FAIL, L PASS), 5 c5 (P1' skipped on
//          a renamed oracle frame: FAIL while S806 moved - its histogram before the skipped call (region c5pre)
//          differs from the one after it -, CONTROL_BLIND if it moved and no diff, VACUOUS parked), 6 O-CLR against
//          V + 1 code (must FAIL). Control runs sample O-MAT-img only. 99 (O-MAT-draw's A/A run) is ignored:
//          O-MAT-draw is not built.
//   gta4_quest_n2_oracle N, gta4_quest_n2_neg <id> (uint, hot reload, default 0).
// Refusals (quest_n2::N2Latch; "n2 refused" on a change): a debug.gta4.nfg_ceiling bit (all), no timestamps (work
// bits), not built (2 live, 16, 32), the trip, MAT failed (an O-MAT FAIL, a P1' failure on a renamed frame), D5 on
// (nd_chain bit 16 / debt (c)), not the paged indexed descriptor backend, n2_shaders_spv.h a placeholder.
// GPU SAFETY: N2's own quest_nfg::NfgTrip (60 ms floor, 2x median for 3 frames, 200 ms absolute) fed by N0's frame
// bracket timestamps (NfgFrameStart opens them while a work bit is latched): a trip drops every n2 bit from the NEXT
// latch on until the cvar changes ("n2 trip"; never mid-frame). New GPU work: P1' (a full-screen R8 pass), X6-MAT
// (once: a 256 x 4 draw + copies), the stale-window P1 (once per restore), and with the oracle the shadow S806 passes
// and the compare dispatches (bounded: one per eye per region).
// LINE (logcat GTA4NFG, every ~5 s while a bit is set, once more after it goes to 0):
//   n2 bits= (names) cvar= f= live[mat,p2,hdr,clr,x2]= refused[..] mat_frames= mat_warm= mat_dual= mat_why[..]
//   p1p=rec:,early:,whole:,norec:,skip_c5:,fail: legacy=dual:,skip: readers_pf= bound_pf= bind_miss= p2_lazy=0
//   p2_rec[w,prechange,ps41,refuse]=0,0,0,0 p2_win_change=0 p7_owner[r4,n2]=0,0 p2_plan[..] p2_ps41_excl=
//   hdr_frames= clr[frames,slots,hit]= clr_why[..] oracle[mat_img:..;mat_per:..;clr:..] neg= trips= gpu_ms=avg/max
//   n= plan_us=avg/max x6= stale=restored:,normal:,force:,frame:,inexact:,pending: audit=slots:,bad:,fallback:
//   shadow=sync:,writes:,resets: or_unavail= (oracle[] also has leg)
//   p2_other=<ps>:<why>*<frames>,..|- p2_smp_bits=<hex> p2_live= (G4-A, at the end of the line)
//   mat_twin=frames:,done:,force: or_clr=taken:,skip:,win:,whole: (+ "n2 mat: twin kinds ..." per kTwin stretch,
//   clr-sample lines carry note=rect=window|whole)
//   + "n2 mat_img-sample ..." / "mat_per-" / "leg-" / "clr-" / "c5pre-sample" per oracle sample (eye, region, diffs, px,
//   first, bbox, verdict); "n2 x6 ..." once (PASS / FAIL, control, first bad texel).

#include "nfg/n2.h"

REXCVAR_DEFINE_UINT32(gta4_quest_n2, 5, "GTA IV/Graphics/Native Renderer",
                      "N2 depth / stencil ownership bits: 1 MAT (stencil "
                      "byte snapshot replaces the 806 alias), 2 P2 lazy (dry-run plan only), 4 HDR (R3 C2), 8 CLR "
                      "(R3 C3 G-buffer colour LOAD -> CLEAR), 16 X2 / 32 variant B (not built), 64 oracle, 128 "
                      "negative controls. 0 = off; default 5 = HDR | MAT")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n2_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "N2 oracle (with gta4_quest_n2 bit 64): every N-th frame O-MAT-img / the periphery check / "
                      "O-CLR, both eyes. 0 = off (fps runs)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n2_p2_live, 0, "GTA IV/Graphics/Native Renderer",
                      "N2 P2 lazy live rename (with gta4_quest_n2 bit 2; Track G step 4 G4-B): 1 = rename 807 to "
                      "RT0's image on planned frames. NOT BUILT yet: read and printed, bit 2 stays the dry run. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n2_p2_track, 0, "GTA IV/Graphics/Native Renderer",
                      "P2 census by VkImage (with gta4_quest_n2 bit 2): 1 = "
                      "a second P2 plan without the guest-memory `touched` scan, RT0's image followed through the "
                      "walk's planned resolve swaps instead (n2 line p2t[...]). Log only: nothing recorded changes. "
                      "+ 2 = the census plan admits rage ps10 (8C77233905D39099) as a reader at stage 0 "
                      "POINT / CLAMP (a what-if; p2t[... ps10[...]]). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n2_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "N2 negative control id (with gta4_quest_n2 bit 128; never in fps runs): 1 c1, 2 c2, 3 c3, "
                      "4 c4 (right twin), 5 c5 (P1' skipped), 6 O-CLR V+1. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kN2CmpWords = 264;                 // n2_cmp.comp's result block
constexpr uint32_t kN2CmpRegions = 10;  // MAT img L/R, MAT periphery L/R, CLR L/R, c5pre L/R, legacy (806) L/R
constexpr uint32_t kN2RegMat = 0, kN2RegPer = 2, kN2RegClr = 4, kN2RegC5Pre = 6, kN2RegLeg = 8;
// X6-MAT's buffer: RGBA8 256 x 4 (4096 B), R8 256 x 4 (1024 B), the R32G32B32A32_UINT result 256 x 4 (16384 B)
constexpr VkDeviceSize kN2X6Rgba = 0, kN2X6R8 = 4096, kN2X6Out = 5120, kN2X6Size = 5120 + 16384;
constexpr VkDeviceSize kN2CmpStride = kN2CmpWords * 4;
}  // namespace

struct Gta4NativeGraphicsSystem::N2State {
  // ---- latch ----
  uint32_t latched_frame = UINT32_MAX;
  uint64_t latch_count = 0;
  uint32_t cvar = 0, oracle = 0, neg = 0, bits = 0;
  uint32_t tripped = 0, failed = 0;
  std::array<uint32_t, quest_n2::kRfCount> refused{};
  bool p2_dry = false;
  uint32_t last_logged = 0;
  quest_nfg::NfgTrip trip;  // N2's own trip instance (GPU time trip)
  // ---- MAT (one, for the frame's single packed alias) ----
  struct Mat {
    const NativeTextureImage* alias = nullptr;  // the 806 it shadows (pointer compared only)
    VkImage alias_image = VK_NULL_HANDLE;        // 806's VkImage when MAT was created (a recreation retires MAT)
    nd_dr::Image img;                            // R8_UNORM eye image (img.view: the attachment view)
    VkImageView rview = VK_NULL_HANDLE;          // the sampled view {R,R,R,R}
    uint64_t lifetime = 0;                       // its own descriptor lifetime (next_native_image_lifetime_)
    bool stamped = false;                        // MAT's own early-out stamps are valid
    uint64_t src_lifetime = 0;
    NativeSurfaceAspectContent src_content{};
    bool last_in_frame = false;                  // MAT's last write was an in-frame call (both eyes' windows)
    // a P1' write was recorded inside a recorded stereo frame since MAT's creation: the stereo layer has twinned it
    // then (its first in-frame barrier / scope; quest_n2::N2TwinCheck)
    bool stereo_written = false;
    uint32_t twin_run = 0;  // consecutive kTwin plans (the stretch is logged when it ends)
    quest_n2::N2MatWarm warm;
  } mat;
  struct Retired {
    uint64_t latch = 0;
    nd_dr::Image img;
    VkImageView rview = VK_NULL_HANDLE;
  };
  std::vector<Retired> retired;
  // the alias whose stamps the live frames reset (lifetime 0, its legacy writes skipped): restored from MAT's stamps
  // at the next frame that does not rename (quest_n2::N2Restore806)
  uint64_t dirty_gen = 0;
  // the restored alias whose WINDOW is still stale (quest_n2::N2StaleFixAt); stale_exact: today's last write on it was
  // an in-frame call (its windows hold the version its stamps name); reader_first: this frame's plan has a reader of
  // it before any in-frame refresh (resolve into its source) -> the fix at N2FrameStart
  uint64_t stale_gen = 0;
  bool stale_exact = false, reader_first = false, stale_readers = false;
  // ---- the frame plan (PrepareFrameTextures) ----
  uint32_t plan_frame = UINT32_MAX;
  quest_n2::N2MatDecision mat_d;
  uint64_t mat_alias_gen = 0;
  NativeTextureImage* mat_alias_img = nullptr;
  uint32_t mat_stage_bits = 0;
  uint32_t readers = 0;
  bool installed = false;
  bool audit_fallback = false;  // the page-slot audit missed: this frame records dual (the legacy P1 too), MAT off
  std::vector<quest_n2::N2MatReader> plan_readers;
  std::vector<std::pair<const NativeCommand*, uint32_t>> reader_cmds;  // (reader, CTAB stage) for the slot audit
  // lockless prover memo (NdD5ProvenCached needs nd_d5_) and sampler memo
  struct ShaderMemo {
    const NativeShader* ps = nullptr;
    uint64_t hash = 0;
    bool proven = false;
  };
  std::vector<ShaderMemo> shader_memo;
  struct SamplerMemo {
    uint64_t lifetime = 0;
    xenos::xe_gpu_texture_fetch_t fetch{};
    bool nearest = false;
    VkSampler sampler = VK_NULL_HANDLE;
  };
  std::array<SamplerMemo, 8> sampler_memo{};
  uint32_t sampler_next = 0;
  // ---- P2's dry-run reader gate (G4-A): the POINT / CLAMP memo (807's image lifetime + the fetch), the window's
  // refused readers (p2_other=) and failing sampler properties (p2_smp_bits=), gta4_quest_n2_p2_live as latched ----
  struct P2SamplerMemo {
    uint64_t lifetime = 0;
    xenos::xe_gpu_texture_fetch_t fetch{};
    uint32_t bad = 0;  // the failing properties (0 = POINT / CLAMP)
    bool valid = false;
  };
  std::array<P2SamplerMemo, 8> p2_sampler_memo{};
  uint32_t p2_sampler_next = 0;
  quest_n2::N2P2OtherTally p2_other;
  uint32_t p2_smp_bits = 0, p2_live = 0;
  const std::vector<NativeCommand*>* p2_cmds = nullptr;  // (the walk's commands, set around N2P2DryPlan only)
  // ---- (gta4_quest_n2_p2_track): the census of this frame's walk ----
  bool p2_track = false;
  bool p2_track_ps10 = false;  // (gta4_quest_n2_p2_track bit 2)
  bool p2t_ps10 = false;       // the current census plan admitted a ps10 reader
  quest_n2::N2P2Track p2t;
  quest_n2::N2P2Why p2t_plan = quest_n2::N2P2Why::kOff;  // the plan without `touched`
  const NativeCommand* p2t_p2 = nullptr;                 // P2 (the walk begins the track there)
  const NativeCommand* p2t_last = nullptr;               // the plan's last reader of 807
  size_t p2t_p2_index = 0, p2t_last_index = 0;
  uint64_t p2t_g807 = 0;
  bool p2t_pending = false;  // planned, the end hook not reached yet
  uint32_t p2t_logged = 0;
  // ---- the recorded frame ----
  bool in_frame = false, whole = false;
  uint32_t win_bits = 0;
  uint32_t frame = 0;
  bool p1p_whole = false, legacy_whole = false;  // this frame: P1' / the legacy P1 recorded on a whole-eye frame
  bool c5_skip = false;
  bool clr_hit_this_frame = false;  // this frame applied a CLR CLEAR (clr_hit_frames counts frames)
  bool shadow_on = false;  // bits 1 + 64 with gta4_quest_n2_oracle N: S806 shadows today's 806 on every call
  // ---- bind audit ----
  std::vector<const NativeCommand*> bound;
  // ---- oracle ----
  struct Oracle {
    nd_dr::Image s806;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kN2CmpRegions> sets{};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    NativeUploadBuffer result{};
    bool coherent = true, ready = false, failed = false;
    uint32_t counter = 0;
    bool frame = false;        // this recorded frame samples
    bool clr_taken = false;     // this frame's CLR sample was recorded
    // the shadow of today's 806 (S806): its own early-out stamps; synced = an in-frame whole-eye call wrote it since
    // its creation / since the shadow (re)started, and it has seen every call of the alias since
    const NativeTextureImage* shadow_alias = nullptr;
    bool shadow_stamped = false, shadow_synced = false;
    bool twin_checked = false;  // S806's twin kind was checked against 806's at its first sync
    uint64_t shadow_lifetime = 0;
    NativeSurfaceAspectContent shadow_content{};
    bool c5_pre = false;        // this frame's c5 call dispatched the c5pre regions (S806 before the skipped call)
    // the pending sample (one at a time)
    bool pending = false;
    uint32_t pending_slot = 0;
    uint64_t pending_latch = 0;
    uint32_t pending_frame = 0;
    uint32_t regions = 0;       // bit r: region r was dispatched
    uint32_t neg = 0;
    uint64_t expect[kN2CmpRegions] = {};  // the pixel count each region must compare
    std::string note[kN2CmpRegions];
  } o;
  // ---- X6-MAT (once per process) ----
  struct X6 {
    uint8_t state = 0;  // 0 not run, 1 recorded (pending readback), 2 PASS, 3 FAIL
    nd_dr::Image rgba, r8, out;
    VkImageView r8view = VK_NULL_HANDLE;
    NativeUploadBuffer buf{};
    bool coherent = true;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;  // a renamed reader's own sampler (from the plan)
    uint32_t slot = 0, frame = 0;
    uint64_t latch = 0;
  } x6;
  // ---- counters (cumulative; the 5 s line prints window deltas) ----
  struct Counters {
    uint64_t frames = 0, mat_frames = 0, mat_live = 0, mat_warming = 0;
    std::array<uint64_t, size_t(quest_n2::N2MatWhy::kCount)> mat_why{};
    uint64_t p1p = 0, p1p_early = 0, p1p_whole = 0, p1p_norec = 0, p1p_skip_c5 = 0, p1p_fail = 0;
    uint64_t legacy_dual = 0, legacy_skip = 0, view_taken = 0;
    uint64_t readers = 0, bound = 0, bind_miss = 0, bind_miss_frames = 0;
    uint64_t warm_set = 0, warm_lost = 0, mat_created = 0, mat_failed = 0, restored = 0;
    uint64_t stale_normal = 0, stale_force = 0, stale_frame = 0, stale_inexact = 0;
    uint64_t slot_checked = 0, slot_bad = 0, audit_fallback = 0;
    uint64_t shadow_writes = 0, shadow_resets = 0, or_unavail = 0;
    uint64_t p2_plans = 0, p2_ps41_excl = 0;
    std::array<uint64_t, size_t(quest_n2::N2P2Why::kCount)> p2_why{};
    // Census plans / verdicts, frames per event (768, p7, attach, resolve, handoff), the hook's misses (P2 / last
    // reader pointers, RT0's surface, a swap at P2, a track never begun or never reaching the last reader without a
    // touch: quest_n2::N2P2TrackMiss) and walks that never reached the end hook
    uint64_t p2t_plans = 0, p2t_miss = 0, p2t_lost = 0;
    // census plans that admitted ps10 readers, those readers, the frames of them the track judged would, and the
    // frames whose p7 payment point came before the last reader of 807
    uint64_t p2t_ps10_plans = 0, p2t_ps10_readers = 0, p2t_ps10_would = 0, p2t_p7_before = 0;
    std::array<uint64_t, size_t(quest_n2::N2P2Why::kCount)> p2t_why{};
    std::array<uint64_t, quest_n2::kP2TCount> p2t_touch{};
    uint64_t hdr_frames = 0, clr_frames = 0, clr_slots = 0, clr_hit = 0, clr_hit_frames = 0;
    std::array<uint64_t, size_t(quest_n2::N2ClrWhy::kCount)> clr_why{};
    uint64_t plan_ns = 0, plan_ns_max = 0, plans = 0;
    uint64_t gpu_n = 0, trips = 0;
    double gpu_sum = 0.0;
    quest_n2::N2Tally or_mat, or_per, or_clr, or_leg;
    uint64_t or_skip = 0;
    // MAT's kTwin stretches (frames planned kTwin, stretches ended by a twin check, P1' calls forced past the early-out
    // to twin MAT) and O-CLR's own engagement (slots taken, skipped, compared on window / whole rects) - the validator
    // requires windowed CLR samples and bounds O-CLR's skips
    uint64_t twin_frames = 0, twin_done = 0, twin_force = 0;
    uint64_t or_clr_taken = 0, or_clr_skip = 0, or_clr_win = 0, or_clr_whole = 0;
  } c, w0;
  double gpu_max = 0.0;
};

// ------------------------------------------------------------------------------------------------- the latch ----
// NfgLatch (PrepareFrameTextures, else RecordNativeFrame before NdR3LatchFrame), once per present.
void Gta4NativeGraphicsSystem::N2Latch(uint32_t submitted_frame) {
  const uint32_t cvar = REXCVAR_GET(gta4_quest_n2);
  if (!n2_) [[likely]] {
    if (!cvar) {
      n2_bits_ = 0;
      n2_clr_feed_ = false;
      g_nd_r3_n2_loads = 0;
      return;
    }
    n2_ = std::make_shared<N2State>();
  }
  N2State& s = *n2_;
  if (s.latched_frame == submitted_frame) return;
  s.latched_frame = submitted_frame;
  ++s.latch_count;
  ++s.c.frames;
  if (cvar != s.cvar) {
    NfgLog(fmt::format("n2 gta4_quest_n2 {:#x} ({}) -> {:#x} ({})", s.cvar, quest_n2::N2BitsText(s.cvar), cvar,
                       quest_n2::N2BitsText(cvar)));
    if (!s.cvar) N2WindowReset();  // (an off period must not leak into the first armed window)
    s.cvar = cvar;
    s.tripped = s.failed = 0;
    s.trip.Reset();
  }
  s.oracle = REXCVAR_GET(gta4_quest_n2_oracle);
  s.neg = REXCVAR_GET(gta4_quest_n2_neg);
  s.p2_track = REXCVAR_GET(gta4_quest_n2_p2_track) != 0;  // (hot reload)
  s.p2_track_ps10 = (REXCVAR_GET(gta4_quest_n2_p2_track) & 2u) != 0;
  if (const uint32_t p2_live = REXCVAR_GET(gta4_quest_n2_p2_live); p2_live != s.p2_live) {
    // (G4-A) the live rename is G4-B: bit 2 stays the dry run whatever gta4_quest_n2_p2_live says
    NfgLog(fmt::format("n2 gta4_quest_n2_p2_live {} -> {}: the live P2 rename is not built (G4-B) - bit 2 stays the "
                       "dry run",
                       s.p2_live, p2_live));
    s.p2_live = p2_live;
  }
  quest_n2::N2LatchIn in;
  in.cvar = cvar;
  in.ceiling = nfg_ ? quest_nfg::CeilDirty(nfg_->want) : 0u;  // (a clean ceiling keeps N2)
  in.timestamps = !(cvar & quest_n2::kN2Work) || (nfg_ && NfgTripInit());
  in.tripped = s.tripped;
  in.failed = s.failed;
  in.d5 = (REXCVAR_GET(gta4_quest_nd_chain) & kNdR3ChainD5) != 0 || NdR3DebtOpen(kNdR3DebtC);
  in.paged = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_;
  in.shaders = ::quest_nd::kN2ShadersSpvValid;
  // (NdR3Latch's own activity predicate, read before it runs: CLR needs its known-clear table)
  in.r3_active = REXCVAR_GET(gta4_quest_nd_loads) != 0 || REXCVAR_GET(gta4_quest_nd_r3_dryrun) ||
                 REXCVAR_GET(gta4_quest_nd_r3_oracle) != 0;
  const quest_n2::N2LatchOut out = quest_n2::N2Latch(in);
  if (out.refused != s.refused) {
    std::string why;
    for (uint32_t r = 0; r < quest_n2::kRfCount; ++r)
      if (out.refused[r])
        why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_n2::kRefuseNames[r],
                           quest_n2::N2BitsText(out.refused[r]));
    NfgLog(fmt::format("n2 refused: [{}] -> bits {:#x} ({})", why.empty() ? "-" : why, out.bits,
                       quest_n2::N2BitsText(out.bits)));
    s.refused = out.refused;
  }
  if (!(out.bits & quest_n2::kN2Mat) && s.mat.warm.warm) {
    s.mat.warm.LegacyFrame();  // (MAT off: 806 is the only writer again)
    ++s.c.warm_lost;
  }
  s.bits = out.bits;
  s.p2_dry = out.p2_dry;
  n2_bits_ = out.bits;
  n2_clr_feed_ = (out.bits & quest_n2::kN2Clr) != 0;
  g_nd_r3_n2_loads = (out.bits & quest_n2::kN2Hdr) ? kNdR3LoadC2 : 0u;
  if (out.bits & quest_n2::kN2Hdr) ++s.c.hdr_frames;
  // the shadow of today's 806 runs while MAT and the oracle are latched; any gap breaks its sync
  const bool shadow = (out.bits & quest_n2::kN2Mat) && (out.bits & quest_n2::kN2Oracle) && s.oracle != 0;
  if (!shadow && s.shadow_on) {
    s.o.shadow_synced = s.o.shadow_stamped = false;
    ++s.c.shadow_resets;
  }
  s.shadow_on = shadow;
  // retired MAT images (8 latches later: no slot still records them)
  if (!s.retired.empty()) {
    auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* device = vp ? vp->vulkan_device() : nullptr;
    std::erase_if(s.retired, [&](N2State::Retired& r) {
      if (s.latch_count - r.latch < 8) return false;
      if (device && r.rview) device->functions().vkDestroyImageView(device->device(), r.rview, nullptr);
      nd_dr::DestroyImage(device, r.img);
      return true;
    });
  }
}

// ----------------------------------------------------------------------------------------------- the plan ----
// The first reader of the alias `alias_gen` and the first in-frame refresh of it (a resolve into its source
// generation: RefreshPackedDepthAliases) in the frame's commands: readers -> *has_reader; a reader before every
// refresh (or no refresh at all) -> true.
bool Gta4NativeGraphicsSystem::N2ReaderFirst(const std::vector<NativeCommand*>& commands, uint64_t alias_gen,
                                            bool* has_reader) const {
  if (has_reader) *has_reader = false;
  const auto entry = native_texture_images_.find(alias_gen);
  const NativeTextureImage* alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
  if (!alias || !alias->source || !alias->source->packed_depth_source) return false;
  const uint64_t source_gen = alias->source->packed_depth_source->generation;
  for (const NativeCommand* c : commands) {
    if (c->type == CommandType::kResolve && c->resolve_destination &&
        c->resolve_destination->generation == source_gen)
      return false;  // (refreshed before any reader)
    if (c->type != CommandType::kDrawPrimitive && c->type != CommandType::kDrawPrimitiveUp &&
        c->type != CommandType::kDrawIndexedPrimitive)
      continue;
    for (uint32_t m = c->used_texture_mask; m; m &= m - 1u) {
      const uint32_t st = uint32_t(std::countr_zero(m));
      if (st >= c->textures.size()) break;
      if (c->textures[st] && c->textures[st]->generation == alias_gen) {
        if (has_reader) *has_reader = true;
        return true;
      }
    }
  }
  return false;
}

// PrepareFrameTextures right after NfgPlanFrame (the records' view is open; the walk has not begun).
void Gta4NativeGraphicsSystem::N2PlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  n2_mat_frame_ = n2_mat_walk_ = n2_mat_audit_ = n2_alias_hook_ = false;
  n2_p2_track_walk_ = n2_p2_track_end_ = false;  // (armed again by N2P2DryPlan only)
  if (!n2_) [[likely]] return;
  N2State& s = *n2_;
  s.installed = s.audit_fallback = false;
  s.readers = 0;
  s.mat_alias_img = nullptr;
  s.mat_alias_gen = 0;
  s.mat_stage_bits = 0;
  s.bound.clear();
  s.reader_cmds.clear();
  s.mat_d = {};
  s.reader_first = s.stale_readers = false;
  const uint64_t t0 = NdNowNs();
  if (s.bits & quest_n2::kN2Mat) {
    s.plan_frame = submitted_frame;
    N2MatPlan(commands, submitted_frame);
  }
  // A frame that does not rename after live frames: 806 takes MAT's stamps back and its window is marked stale.
  if (s.dirty_gen && !s.mat_d.rename) N2MatRestore806();
  if (s.stale_gen && !s.mat_d.rename) s.reader_first = N2ReaderFirst(commands, s.stale_gen, &s.stale_readers);
  if (s.p2_dry) {
    s.p2_cmds = &commands;  // (G4-A: the reader gate's sampler test reads the walk's command i)
    N2P2DryPlan(submitted_frame);
    s.p2_cmds = nullptr;
  }
  if ((s.bits & quest_n2::kN2Mat) || s.p2_dry) {
    const uint64_t ns = NdNowNs() - t0;
    s.c.plan_ns += ns;
    s.c.plan_ns_max = std::max(s.c.plan_ns_max, ns);
    ++s.c.plans;
  }
  n2_alias_hook_ = n2_mat_frame_ || s.stale_gen != 0 || s.shadow_on;
}

// MAT's image for `alias` (created on first use / when 806's image changed; the old one retired 8 latches).
bool Gta4NativeGraphicsSystem::N2MatEnsure(NativeTextureImage& alias) {
  N2State& s = *n2_;
  N2State::Mat& m = s.mat;
  if (m.img.image && m.alias == &alias && m.alias_image == alias.resource.image && m.img.width == alias.width &&
      m.img.height == alias.height)
    return true;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vp ? vp->vulkan_device() : nullptr;
  if (!device) return false;
  if (s.dirty_gen) N2MatRestore806();  // (the old alias takes MAT's stamps back before MAT is retired)
  if (m.img.image || m.rview) s.retired.push_back({s.latch_count, m.img, m.rview});
  m = N2State::Mat{};
  // (the shadow follows MAT's alias: a new alias starts it again)
  s.o.shadow_alias = nullptr;
  s.o.shadow_synced = s.o.shadow_stamped = false;
  ++s.c.mat_created;
  if (next_native_image_lifetime_ == std::numeric_limits<uint64_t>::max()) return false;
  // (vkCreateImage through the stereo layer: an eye-size 2D one-layer image gets its right-eye twin)
  if (!nd_dr::CreateImage(device, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, alias.width, alias.height, m.img)) {
    ++s.c.mat_failed;
    s.failed |= quest_n2::kN2Mat;
    NfgLog(fmt::format("n2 mat: R8 image {}x{} creation failed (MAT off until the cvar changes)", alias.width,
                       alias.height));
    return false;
  }
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = m.img.image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = VK_FORMAT_R8_UNORM;
  vi.components = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R};
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device->functions().vkCreateImageView(device->device(), &vi, nullptr, &m.rview) != VK_SUCCESS) {
    m.rview = VK_NULL_HANDLE;
    nd_dr::DestroyImage(device, m.img);
    ++s.c.mat_failed;
    s.failed |= quest_n2::kN2Mat;
    return false;
  }
  m.alias = &alias;
  m.alias_image = alias.resource.image;
  m.lifetime = ++next_native_image_lifetime_;
  m.warm.Created();
  // (twin kinds: MAT has none until its first in-frame P1' write - the stereo layer twins an eye image lazily)
  NfgLog(fmt::format("n2 mat: created {}x{} lifetime={} for alias {:08X}@{} twin kinds 806={} mat={} (MAT's twin "
                     "comes with its first in-frame write)",
                     alias.width, alias.height, m.lifetime, alias.source ? alias.source->handle : 0u,
                     alias.source ? alias.source->generation : 0u, N2TwinKind(alias.resource.image),
                     N2TwinKind(m.img.image)));
  return true;
}

// The stereo tape's twin of an image: 0 none (mono / not an eye image), 1 a layered image, 2 a separate twin.
uint32_t Gta4NativeGraphicsSystem::N2TwinKind(VkImage image) const {
#if REX_PLATFORM_ANDROID
  if (!image) return 0;
  const VkImage twin = quest_stereo::RightEye(image);
  return !twin ? 0u : twin == image ? 1u : 2u;
#else
  (void)image;
  return 0;
#endif
}

void Gta4NativeGraphicsSystem::N2MatPlan(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  N2State& s = *n2_;
  quest_n2::N2MatFrame f;
  f.bit = true;
  f.old_path = ShouldLogDiagnosticFrame(submitted_frame) ||
               CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeProbes);
  std::vector<quest_n2::N2MatReader>& readers = s.plan_readers;
  readers.clear();
  uint64_t first_alias = 0;
  VkSampler reader_sampler = VK_NULL_HANDLE;
  // The readers: every draw binding a live packed-alias generation at any used stage (the NdCmdLite records when the
  // view is open - one generation compare per sampled stage -, else the commands).
  const auto is_alias = [this](uint64_t g) { return g && packed_alias_generations_.contains(g); };
  const size_t n = commands.size();
  for (size_t i = 0; i < n; ++i) {
    const NativeCommand& c = *View(commands, i);
    if (c.type != CommandType::kDrawPrimitive && c.type != CommandType::kDrawPrimitiveUp &&
        c.type != CommandType::kDrawIndexedPrimitive)
      continue;
    uint32_t mask = 0;
    uint64_t alias = 0;
    for (uint32_t m = c.used_texture_mask; m; m &= m - 1u) {
      const uint32_t st = uint32_t(std::countr_zero(m));
      if (st >= c.textures.size()) break;
      const auto& t = c.textures[st];
      if (!t || !t->packed_depth_source || !is_alias(t->generation)) continue;
      mask |= 1u << st;
      alias = t->generation;
      if (!f.aliases) {
        first_alias = alias;
        f.aliases = 1;
      } else if (alias != first_alias) {
        f.aliases = 2;
      }
    }
    if (!mask) continue;
    quest_n2::N2MatReader r;
    r.alias = alias;
    r.stage_mask = mask;
    const NativeShader* ps = c.pipeline_state ? c.pipeline_state->pixel_shader_resource : nullptr;
    r.ps_hash = ps ? ps->hash : 0;
    // the lockless prover memo (NdD5Proven caches in its store; the memo keeps the lock off the plan)
    bool proven = false, found = false;
    for (const N2State::ShaderMemo& sm : s.shader_memo)
      if (sm.ps == ps && ps && sm.hash == ps->hash) {
        proven = sm.proven;
        found = true;
        break;
      }
    if (!found && ps) {
      bool known = false;
      uint32_t stage = 0;
      proven = NdD5Proven(ps, &stage, &known);
      if (known) {
        if (s.shader_memo.size() >= 64) s.shader_memo.clear();
        s.shader_memo.push_back({ps, ps->hash, proven});
      }
    }
    r.proven = proven;
    const quest_nd_d5::NdD5Family* fam = quest_nd_d5::NdD5FamilyOf(r.ps_hash);
    if (fam && (mask & (1u << fam->stage))) {
      s.reader_cmds.emplace_back(&c, fam->stage);
      const auto entry = native_texture_images_.find(alias);
      NativeTextureImage* image = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
      if (image) {
        const xenos::xe_gpu_texture_fetch_t& fetch = c.texture_fetches[fam->stage];
        bool hit = false;
        VkSampler vs = VK_NULL_HANDLE;
        for (const N2State::SamplerMemo& sm : s.sampler_memo)
          if (sm.lifetime == image->descriptor_lifetime && std::memcmp(&sm.fetch, &fetch, sizeof(fetch)) == 0) {
            r.sampler_nearest = sm.nearest;
            vs = sm.sampler;
            hit = true;
            break;
          }
        if (!hit) {
          NativeSampler* sampler = GetOrCreateSampler(fetch, image, nullptr);
          if (sampler && sampler->sampler) {
            const VkSamplerCreateInfo& si = sampler->creation_info;
            r.sampler_nearest = si.magFilter == VK_FILTER_NEAREST && si.minFilter == VK_FILTER_NEAREST &&
                                si.mipmapMode == VK_SAMPLER_MIPMAP_MODE_NEAREST && !si.anisotropyEnable &&
                                !si.compareEnable && !si.unnormalizedCoordinates &&
                                si.addressModeU != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER &&
                                si.addressModeV != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            vs = sampler->sampler;
            N2State::SamplerMemo& sm = s.sampler_memo[s.sampler_next++ % s.sampler_memo.size()];
            sm.lifetime = image->descriptor_lifetime;
            sm.fetch = fetch;
            sm.nearest = r.sampler_nearest;
            sm.sampler = vs;
          }
        }
        // X6-MAT samples with a proven reader's own sampler (the first one the plan meets)
        if (r.sampler_nearest && proven && !reader_sampler) reader_sampler = vs;
      }
    }
    readers.push_back(r);
  }
  NativeTextureImage* alias = nullptr;
  uint32_t k806 = 0, kmat = 0;
  bool twin_seen = false;
  if (f.aliases == 1) {
    const auto entry = native_texture_images_.find(first_alias);
    alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
    NativeTextureImage* source = nullptr;
    if (alias && alias->source && alias->source->packed_depth_source) {
      const auto se = native_texture_images_.find(alias->source->packed_depth_source->generation);
      source = se != native_texture_images_.end() ? se->second.get() : nullptr;
      f.swizzle_ok = uint32_t(alias->source->fetch.swizzle) == quest_n2::kN2Swizzle;
      const xenos::TextureFormat sf = alias->source->packed_depth_source->info.format;
      constexpr VkImageAspectFlags kDs = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
      f.source_ok = source && (sf == xenos::TextureFormat::k_24_8 || sf == xenos::TextureFormat::k_24_8_FLOAT) &&
                    source->aspect == kDs && source->view_type == VK_IMAGE_VIEW_TYPE_2D && source->mip_levels == 1 &&
                    source->samples == VK_SAMPLE_COUNT_1_BIT && source->resource.image &&
                    alias->format == VK_FORMAT_R8G8B8A8_UNORM && alias->mip_levels == 1 &&
                    alias->width == source->width && alias->height == source->height && alias->resource.image;
    }
    if (f.swizzle_ok && f.source_ok) f.image_ok = N2MatEnsure(*alias);
    // MAT twinned like 806: a mono MAT under a twinned 806 would give both eyes one image. The stereo layer twins MAT
    // only at its first in-frame write (fix: refusing P1' until MAT had a twin left mat_why[image] on every frame) -
    // until then kTwin, a dual-write state.
    if (f.image_ok) {
      k806 = N2TwinKind(alias->resource.image);
      kmat = N2TwinKind(s.mat.img.image);
      twin_seen = true;
      const quest_n2::N2TwinState t = quest_n2::N2TwinCheck(k806, kmat, s.mat.stereo_written);
      f.twin_ok = t == quest_n2::N2TwinState::kOk;
      f.twin_pending = t == quest_n2::N2TwinState::kPending;
      if (t == quest_n2::N2TwinState::kBad && (s.c.mat_frames % 300) == 0)
        NfgLog(fmt::format("n2 mat: twin kind 806={} mat={} after an in-frame write (mat_why image)", k806, kmat));
    }
  }
  if (reader_sampler && !s.x6.sampler) s.x6.sampler = reader_sampler;
  f.warm = s.mat.warm.warm && f.image_ok;
  f.x6_ok = s.x6.state == 2;
  quest_n2::N2MatDecision d = quest_n2::N2MatDecide(f, readers);
  // The rename: 806's slot holds MAT's view for the whole walk (prepared before the first reader). A planned resolve
  // swap that already rebinds 806 (not expected: 806 is never a resolve destination) leaves the readers on 806 -
  // then this frame writes both (the dual write), as a warming frame.
  if (d.rename && alias) {
    if (prepared_texture_views_.contains(alias)) {
      d.rename = false;
      d.why = quest_n2::N2MatWhy::kWarming;
      ++s.c.view_taken;
    } else {
      prepared_texture_views_[alias] = {s.mat.rview, s.mat.lifetime};
      s.installed = true;
    }
  }
  s.mat_d = d;
  ++s.c.mat_why[size_t(d.why)];
  ++s.c.mat_frames;
  if (d.rename) ++s.c.mat_live;
  else if (d.p1prime) ++s.c.mat_warming;
  // MAT's kTwin stretch: counted, and logged once it ends at a twin check (expected: one or a few frames per MAT
  // creation; a long stretch = the in-frame P1' call never reached MAT - see the forced write in N2MatAtAlias)
  if (d.why == quest_n2::N2MatWhy::kTwin) {
    ++s.mat.twin_run;
    ++s.c.twin_frames;
  } else if (s.mat.twin_run && twin_seen) {
    ++s.c.twin_done;
    NfgLog(fmt::format("n2 mat: twin kinds 806={} mat={} after {} twin frame(s) f={} (mat_why {})", k806, kmat,
                       s.mat.twin_run, submitted_frame, quest_n2::kMatWhyNames[size_t(d.why)]));
    s.mat.twin_run = 0;
  }
  // A frame whose readers read 806 while the bit is on: 806 may get a newer periphery than MAT (cools MAT). A warming
  // (or no_x6) frame writes both (dual) and keeps the state; a kTwin frame cools it (quest_n2::N2MatCools: a MAT
  // warmed while both kinds read 0 would go live right after a windowed write created its twin).
  bool q3s_cooled = false;
  if (quest_n2::N2MatCools(d) && s.mat.warm.warm) {
    s.mat.warm.LegacyFrame();
    ++s.c.warm_lost;
    q3s_cooled = true;
  }
#if REX_PLATFORM_ANDROID
  // (Q3S PHASE A, quest/stereo/q3s_phase_logic.h) MAT goes live only after an in-frame whole-eye dual write: ask for a
  // real whole-eye frame while it waits for one, and on the frame that cools it (a no-op unless debug.gta4.q3s_whole
  // routes the scheduled refreshes). no_x6 waits for the probe, not for a frame.
  if (q3s_cooled || d.why == quest_n2::N2MatWhy::kWarming || d.why == quest_n2::N2MatWhy::kTwin) [[unlikely]]
    quest_stereo::Q3sWholeAsk(quest_stereo::kQ3sAskMat);
#else
  (void)q3s_cooled;
#endif
  if (d.p1prime) {
    s.mat_alias_img = alias;
    s.mat_alias_gen = first_alias;
    s.readers = uint32_t(readers.size());
    for (const quest_n2::N2MatReader& r : readers) s.mat_stage_bits |= r.stage_mask;
    s.c.readers += d.rename ? readers.size() : 0;
  }
  n2_mat_frame_ = d.p1prime;
  n2_mat_walk_ = d.rename;
  n2_mat_audit_ = d.rename && !readers.empty();
  if (d.first_bad != UINT32_MAX && d.first_bad < readers.size() && (s.c.mat_frames % 300) == 1) {
    const quest_n2::N2MatReader& r = readers[d.first_bad];
    NfgLog(fmt::format("n2 mat refuse f={} why={} reader={} ps={:016X} stages={:#x} proven={} nearest={}",
                       submitted_frame, quest_n2::kMatWhyNames[size_t(d.why)], d.first_bad, r.ps_hash, r.stage_mask,
                       r.proven ? 1 : 0, r.sampler_nearest ? 1 : 0));
  }
}

// A frame that does not rename after live frames (quest_n2::N2Restore806): the alias the live frames skipped takes
// MAT's stamps (= today's 806 stamps while MAT was live), so its prepare-time call early-outs as today's P1 would; its
// WINDOW is still stale (the live frames skipped the windowed legacy writes): marked for quest_n2::N2StaleFixAt.
bool Gta4NativeGraphicsSystem::N2MatRestore806() {
  N2State& s = *n2_;
  const uint64_t gen = s.dirty_gen;
  s.dirty_gen = 0;
  const auto entry = native_texture_images_.find(gen);
  NativeTextureImage* alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
  if (!alias || alias != s.mat.alias || !s.mat.stamped) return false;
  uint64_t lifetime = alias->packed_source_image_lifetime;
  if (!quest_n2::N2Restore806(lifetime, s.mat.src_lifetime, uint64_t(0))) return false;
  alias->packed_source_image_lifetime = lifetime;
  alias->packed_source_content = s.mat.src_content;
  s.stale_gen = gen;
  s.stale_exact = s.mat.last_in_frame;  // (today's last write on the alias = MAT's last write)
  ++s.c.restored;
  return true;
}

// P2 lazy, dry run (bit 2): the plan predicate over the frame's records (the NFG classifier's roles). G4-A: the reader
// gate's POINT / CLAMP test reads the sampler of the walk's command i (the accepted records' pointer array is the walk's:
// NdLitePlanBegin), as N2MatPlan does - GetOrCreateSampler on the command's fetch and 807's image (a cache hit or the
// sampler the walk creates for the same draw), memoized per image lifetime + fetch.
void Gta4NativeGraphicsSystem::N2P2DryPlan(uint32_t submitted_frame) {
  N2State& s = *n2_;
  if (!nd_lite_view_) {
    ++s.c.p2_why[size_t(quest_n2::N2P2Why::kOff)];
    return;
  }
  quest_nfg::NfgFrameIn in;
  in.eye_w = nfg_eye_w_;
  in.eye_h = nfg_eye_h_;
  const quest_nfg::NfgLiteAccess access{nd_lite_view_, uint32_t(CommandType::kPresent)};
  // (the census / a ceiling plan already classified this frame: reuse it)
  const bool have = nfg_ && nfg_->plan_ok && nfg_->plan_frame == submitted_frame;
  const quest_nfg::NfgFramePlan own = have ? quest_nfg::NfgFramePlan{} : quest_nfg::Classify(access, in);
  const NdGmRoles& roles = have ? nfg_->plan.roles : own.roles;
  // R4's 0x20 skip planned for this frame. NOT `committed` - NdR4PlanPrepare clears it for the frame and only
  // NdR4PlanCommit (after the walk) sets it, so at this point it is always false; the plan's frame and reason are
  // final after NdR4PlanPrepare (nd_r4.inc: s.reason = s.plan.reason).
  const bool r4_nops41 = nd_r4_ && (nd_r4_->bits & kNdR4NoPs41) && nd_r4_->plan_frame == submitted_frame &&
                         nd_r4_->reason == kNdR4Ok;
  // (vrs_win_align is a stereo-layer property read at record time; the dry run assumes its default, on: [A])
  const auto point_clamp = [&](size_t i, uint32_t stage) -> bool {
    uint32_t bad = 128u;  // (no command / image / sampler: not proven POINT / CLAMP)
    const NativeCommand* c = s.p2_cmds && i < s.p2_cmds->size() ? (*s.p2_cmds)[i] : nullptr;
    if (c && nd_lite_view_->Rec(i).cmd == static_cast<const void*>(c) && stage < c->textures.size() &&
        c->textures[stage]) {
      const auto entry = native_texture_images_.find(c->textures[stage]->generation);
      const NativeTextureImage* image = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
      if (image) {
        const xenos::xe_gpu_texture_fetch_t& fetch = c->texture_fetches[stage];
        bool hit = false;
        for (const N2State::P2SamplerMemo& m : s.p2_sampler_memo)
          if (m.valid && m.lifetime == image->descriptor_lifetime && std::memcmp(&m.fetch, &fetch, sizeof(fetch)) == 0) {
            bad = m.bad;
            hit = true;
            break;
          }
        if (!hit) {
          NativeSampler* sampler = GetOrCreateSampler(fetch, image, nullptr);
          if (sampler && sampler->sampler) {
            const VkSamplerCreateInfo& si = sampler->creation_info;
            bad = 0;
            if (si.magFilter != VK_FILTER_NEAREST || si.minFilter != VK_FILTER_NEAREST) bad |= 1u;
            if (si.mipmapMode != VK_SAMPLER_MIPMAP_MODE_NEAREST) bad |= 2u;
            if (si.anisotropyEnable) bad |= 4u;
            if (si.compareEnable) bad |= 8u;
            if (si.unnormalizedCoordinates) bad |= 16u;
            if (si.addressModeU != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE) bad |= 32u;
            if (si.addressModeV != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE) bad |= 64u;
            // a level other than 0 reachable (807's image with mips, a fetch's mip range): the renamed view of
            // I526 has level 0 only
            if (si.minLod != 0.0f || si.maxLod != 0.0f) bad |= 256u;
            N2State::P2SamplerMemo& m = s.p2_sampler_memo[s.p2_sampler_next++ % s.p2_sampler_memo.size()];
            m.lifetime = image->descriptor_lifetime;
            m.fetch = fetch;
            m.bad = bad;
            m.valid = true;
          }
        }
      }
    }
    s.p2_smp_bits |= bad;
    return bad == 0;
  };
  const quest_n2::N2P2Plan p =
      quest_n2::N2P2PlanFrame(access, roles, nfg_eye_w_, nfg_eye_h_, r4_nops41, true, point_clamp);
  ++s.c.p2_plans;
  ++s.c.p2_why[size_t(p.why)];
  s.c.p2_ps41_excl += p.ps41_excluded;
  s.p2_other.Add(p);
  // (gta4_quest_n2_p2_track): the census plan - every gate of today's plan but `touched` (guest memory of RT0
  // between P2 and the last reader); the walk follows RT0's IMAGE through the planned swaps instead (N2P2TrackWalk)
  // and N2P2TrackEnd counts the verdict. Log only; the dry plan above is untouched.
  if (s.p2t_pending) ++s.c.p2t_lost;  // the previous walk left before its end hook (return false / retry)
  s.p2t_pending = false;
  if (!s.p2_track) return;
  quest_n2::N2P2ReaderGate gate;
  gate.admit_ps10 = s.p2_track_ps10;  // (false = today's census)
  const quest_n2::N2P2Plan q = quest_n2::N2P2PlanFrame(access, roles, nfg_eye_w_, nfg_eye_h_, r4_nops41, true,
                                                       point_clamp, gate, true);
  ++s.c.p2t_plans;
  s.p2t_ps10 = q.ps10 != 0;
  if (q.ps10) {
    ++s.c.p2t_ps10_plans;
    s.c.p2t_ps10_readers += q.ps10;
  }
  if (q.why != quest_n2::N2P2Why::kWould) {
    ++s.c.p2t_why[size_t(q.why)];
    return;
  }
  const auto cmd = [&](size_t i) -> const NativeCommand* {
    const NativeCommand* c = s.p2_cmds && i < s.p2_cmds->size() ? (*s.p2_cmds)[i] : nullptr;
    return c && nd_lite_view_->Rec(i).cmd == static_cast<const void*>(c) ? c : nullptr;
  };
  const NativeCommand* p2c = cmd(q.p2);
  const NativeCommand* last = cmd(q.last_reader);
  if (!p2c || !last || p2c->type != CommandType::kResolve || !p2c->resolve_destination || q.last_reader <= q.p2) {
    ++s.c.p2t_miss;  // (fail closed: counted as no_p2)
    ++s.c.p2t_why[size_t(quest_n2::N2P2Why::kNoP2)];
    return;
  }
  s.p2t = quest_n2::N2P2Track{};
  s.p2t_plan = q.why;
  s.p2t_p2 = p2c;
  s.p2t_last = last;
  s.p2t_p2_index = q.p2;
  s.p2t_last_index = q.last_reader;
  s.p2t_g807 = p2c->resolve_destination->generation;
  s.p2t_pending = true;
  n2_p2_track_walk_ = n2_p2_track_end_ = true;
}

// One walk command (after PlanResolveSwap planned its swap). Begins at P2 (RT0's surface as D4 finds it: the surface
// image of P2's source, its placement owner first; P2 itself is not fed), then feeds every later command to
// N2P2TrackStep until quest_n2::N2P2TrackDone (a touch, or past the last reader of 807 with the track ended; else up
// to the end hook: 768 / p7 after the reader are counted too).
void Gta4NativeGraphicsSystem::N2P2TrackWalk(const NativeCommand& command, size_t command_index) {
  if (!n2_) {
    n2_p2_track_walk_ = n2_p2_track_end_ = false;
    return;
  }
  N2State& s = *n2_;
  quest_n2::N2P2Track& k = s.p2t;
  const NdR3ChainAccess acc{nullptr, this};
  const bool planned_swap = command.type == CommandType::kResolve &&
                            command.resolve_swap < planned_resolve_swaps_.size() &&
                            planned_resolve_swaps_[command.resolve_swap].command == &command;
  if (!k.begun) {
    if (&command != s.p2t_p2) return;
    NativeSurfaceImage* surface = nullptr;
    ResolveCommand r{};
    if (command.bytes.size() >= sizeof(ResolveCommand)) {
      std::memcpy(&r, command.bytes.data(), sizeof(ResolveCommand));
      surface = GetOrCreateSurfaceImage(r.source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
      if (const NativePlacementOwner* owner = FindPlacementOwner(r.source, false))
        if (owner->image) surface = owner->image;
    }
    // (fail closed: no surface, or P2 swapped - I526 would sit in 807's texture, not in RT0; the track stays unbegun
    // and N2P2TrackEnd counts the frame in miss= / no_p2)
    if (!surface || planned_swap) {
      n2_p2_track_walk_ = false;
      return;
    }
    quest_n2::N2P2TrackBegin(k, surface, NdR3ChainAccess::Key(r.source), s.p2t_g807);
    return;
  }
  const PlannedResolveSwap* swap = planned_swap ? &planned_resolve_swaps_[command.resolve_swap] : nullptr;
  quest_n2::N2P2TrackStep(k, command_index, acc.Of(command), swap ? swap->surface : nullptr,
                          swap ? swap->texture : nullptr,
                          swap && command.resolve_destination ? command.resolve_destination->generation : 0,
                          &command == s.p2t_last);
  // (fed past the last reader so 768 / p7 after it are counted; quest_n2::N2P2TrackDone is the host tests' stop
  // rule too)
  if (quest_n2::N2P2TrackDone(k)) n2_p2_track_walk_ = false;
}

// The frame's census verdict (after the walk; N2P2TrackVerdict).
void Gta4NativeGraphicsSystem::N2P2TrackEnd() {
  n2_p2_track_walk_ = n2_p2_track_end_ = false;
  if (!n2_) return;
  N2State& s = *n2_;
  if (!s.p2t_pending) return;
  s.p2t_pending = false;
  const quest_n2::N2P2Track& k = s.p2t;
  const quest_n2::N2P2Why why = quest_n2::N2P2TrackVerdict(s.p2t_plan, k);
  ++s.c.p2t_why[size_t(why)];
  if (quest_n2::N2P2TrackMiss(s.p2t_plan, k)) ++s.c.p2t_miss;  // (never begun / never reached the last reader)
  for (uint32_t t = 0; t < quest_n2::kP2TCount; ++t)
    if ((k.seen >> t) & 1u) ++s.c.p2t_touch[t];
  if (s.p2t_ps10 && why == quest_n2::N2P2Why::kWould) ++s.c.p2t_ps10_would;
  if (k.p7_before) ++s.c.p2t_p7_before;
  if (why == quest_n2::N2P2Why::kTouched && s.p2t_logged < 16) {
    ++s.p2t_logged;
    NfgLog(fmt::format("n2 p2t touched p2={} last={} end={} touch={} kind={} seen={:#x}", s.p2t_p2_index,
                       s.p2t_last_index, k.end, k.touch < quest_n2::kP2TCount ? quest_n2::kP2TouchNames[k.touch] : "?",
                       k.t.end_kind < kNdR3TrackEndKinds ? kNdR3TrackEndNames[k.t.end_kind]
                                                                    : (k.t.end_kind == 11u ? "handoff" : "?"),
                       k.seen));
  }
}

// The prepare walk, per draw while n2_mat_walk_: a reader of MAT's alias (bypasses the lean bindings so the binding
// audit sees it; the full path binds MAT's view through prepared_texture_views_).
bool Gta4NativeGraphicsSystem::N2MatWalkReader(const NativeCommand& command) const {
  const N2State& s = *n2_;
  for (uint32_t m = command.used_texture_mask & s.mat_stage_bits; m; m &= m - 1u) {
    const uint32_t st = uint32_t(std::countr_zero(m));
    if (st < command.textures.size() && command.textures[st] && command.textures[st]->generation == s.mat_alias_gen)
      return true;
  }
  return false;
}

// The binding count: the walk's swapped-view branch bound `view` for `command` / an in-frame reuse inherited it.
void Gta4NativeGraphicsSystem::N2NoteBound(const NativeCommand& command, VkImageView view) {
  N2State& s = *n2_;
  if (view != s.mat.rview || (!s.bound.empty() && s.bound.back() == &command)) return;
  s.bound.push_back(&command);
  n2_mat_audit_ = s.bound.size() < s.readers;
}
void Gta4NativeGraphicsSystem::N2NoteReuse(const NativeCommand& command, const NativeCommand& source) {
  N2State& s = *n2_;
  if (std::find(s.bound.begin(), s.bound.end(), &source) == s.bound.end()) return;
  if (!s.bound.empty() && s.bound.back() == &command) return;
  s.bound.push_back(&command);
  n2_mat_audit_ = s.bound.size() < s.readers;
}

// After the walk (paged backend, before PublishIndexedWorkingSet; the D5 finding-2 pattern): every renamed reader's
// page slot at its CTAB stage (descriptor_page / texture_descriptor_indices) must hold MAT's lifetime and MAT's 2D
// view. A miss: this frame records dual (the legacy P1 writes 806 as today, so a reader left on 806 reads today's
// bytes and one on MAT reads MAT = today's), 806 takes MAT's stamps back (its stale window marked), MAT is latched off
// ("n2 mat-audit ... FAIL").
void Gta4NativeGraphicsSystem::N2WalkEnd(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  N2State& s = *n2_;
  if (!s.mat_d.rename || !s.installed) return;
  const uint64_t want_view = NativeVulkanHandleIdentity(s.mat.rview);
  uint32_t bad = 0;
  std::string first;
  for (const auto& [cmd, stage] : s.reader_cmds) {
    const NativeDescriptorPage* page = cmd->descriptor_page < native_descriptor_pages_.size()
                                           ? &native_descriptor_pages_[cmd->descriptor_page]
                                           : nullptr;
    const uint32_t index =
        stage < cmd->texture_descriptor_indices.size() ? cmd->texture_descriptor_indices[stage] : UINT32_MAX;
    uint64_t gen = 0, view = 0;
    if (page && index < page->image_slots.size()) {
      gen = page->image_slots[index].generation;
      view = NativeVulkanHandleIdentity(page->image_slots[index].views[0]);
    }
    if (gen == s.mat.lifetime && view == want_view) continue;
    if (!bad)
      first = fmt::format("page{}/slot{}/stage{}:want={}:{:X},got={}:{:X}", cmd->descriptor_page, index, stage,
                          s.mat.lifetime, want_view, gen, view);
    ++bad;
  }
  s.c.slot_checked += s.reader_cmds.size();
  s.c.slot_bad += bad;
  if (!bad) return;
  s.audit_fallback = true;
  ++s.c.audit_fallback;
  if (!(s.failed & quest_n2::kN2Mat))
    NfgLog(fmt::format("n2 mat-audit f={} checked={} bad={} first={} verdict=FAIL (this frame dual, MAT off until "
                       "gta4_quest_n2 changes)",
                       submitted_frame, s.reader_cmds.size(), bad, first));
  s.failed |= quest_n2::kN2Mat;
  if (s.dirty_gen) N2MatRestore806();
  if (s.stale_gen) s.reader_first = N2ReaderFirst(commands, s.stale_gen, &s.stale_readers);
  n2_alias_hook_ = true;
}

// ------------------------------------------------------------------------------------------- P1' (record) ----
// One full-screen pass of the packed-alias family into `view` (MAT: kMatSnapshot R8; S806: kPackedDepthAlias RGBA8)
// from the stencil (and depth) views P1 reads; the target goes COLOR_ATTACHMENT -> SHADER_READ_ONLY (*layout).
bool Gta4NativeGraphicsSystem::N2AliasPass(VkCommandBuffer command_buffer, VkImage image, VkImageView view,
                                          VkImageLayout& layout, uint32_t width, uint32_t height, VkFormat format,
                                          NativeResolveConversionPipeline::Kind kind, VkImageView depth_view,
                                          VkImageView stencil_view, const NativeResolveConversionConstants& constants,
                                          const char* label) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const VkPipeline pipeline = GetOrCreateFullscreenPipeline(format, kind);
  if (!pipeline || !view || !frame_descriptor_pool_) return false;
  VkDescriptorSet descriptor = VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo allocation{};
  allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocation.descriptorPool = frame_descriptor_pool_;
  allocation.descriptorSetCount = 1;
  allocation.pSetLayouts = &resolve_conversion_descriptor_set_layout_;
  if (dfn.vkAllocateDescriptorSets(device, &allocation, &descriptor) != VK_SUCCESS) return false;
  std::array<VkDescriptorImageInfo, 2> images{};
  images[0].imageView = depth_view;
  images[1].imageView = stencil_view;
  std::array<VkWriteDescriptorSet, 2> writes{};
  for (uint32_t index = 0; index < writes.size(); ++index) {
    images[index].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[index].dstSet = descriptor;
    writes[index].dstBinding = index;
    writes[index].descriptorCount = 1;
    writes[index].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[index].pImageInfo = &images[index];
  }
  dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  VkRenderingAttachmentInfo attachment{};
  attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  attachment.imageView = view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{};
  rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  rendering.renderArea.extent = {width, height};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &attachment;
  gpu_labels::BeginRendering(vulkan_device, command_buffer, rendering, __func__, diagnostic_submitted_frame_,
                             diagnostic_command_index_);
  dfn.vkCmdBeginRendering(command_buffer, &rendering);
  const VkViewport viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {width, height}};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, resolve_conversion_pipeline_layout_, 0,
                              1, &descriptor, 0, nullptr);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  dfn.vkCmdPushConstants(command_buffer, resolve_conversion_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                         sizeof(constants), &constants);
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, label);
#else
  (void)label;
#endif
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  dfn.vkCmdEndRendering(command_buffer);
  gpu_labels::End(vulkan_device, command_buffer);
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  return true;
}

// The views P1 reads for `source` (the stencil view created on first use; D2: G's views inside the 805 -> G rename,
// outside it an open debt (b) is paid), the source (both aspects) moved to SHADER_READ_ONLY as P1's first barrier.
bool Gta4NativeGraphicsSystem::N2SourceViews(VkCommandBuffer command_buffer, NativeTextureImage& source,
                                            VkImageView& depth_view, VkImageView& stencil_view) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  if (!source.packed_stencil_view) {
    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = source.resource.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = source.format;
    view.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1);
    if (dfn.vkCreateImageView(vulkan_device->device(), &view, nullptr, &source.packed_stencil_view) != VK_SUCCESS) {
      source.packed_stencil_view = VK_NULL_HANDLE;
      return false;
    }
  }
  NativeSurfaceImage* g = nullptr;
  depth_view = source.resource.view;
  stencil_view = source.packed_stencil_view;
  if (nd_r3_chain_) [[unlikely]] {
    depth_view = NdR3D2SampledView(command_buffer, source, source.resource.view, false, &g);
    if (g) stencil_view = NdR3D2SampledView(command_buffer, source, source.packed_stencil_view, true, nullptr);
  }
  const VkImage src_image = g ? g->resource.image : source.resource.image;
  const VkImageLayout src_layout = g ? g->layout : source.layout;
  NdLaBarrier(dfn, command_buffer, src_image, source.aspect, src_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  source.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  if (g) g->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  return true;
}

// The shadow S806 (bits 1 + 64): the legacy P1 into S806 exactly when today's P1 would write 806 (P1's early-out on
// S806's own stamps), on every call of MAT's alias - in-frame (window-clamped by the stereo layer, both eyes) and at
// prepare time (outside the stereo frame: the left image whole, as today's quirk). Synced after an in-frame whole-eye
// write. Returns false when S806 cannot be written (the oracle is then off).
bool Gta4NativeGraphicsSystem::N2ShadowWrite(VkCommandBuffer command_buffer, NativeTextureImage& destination,
                                            const NativeTextureImage& source, VkImageView depth_view,
                                            VkImageView stencil_view, uint32_t format_mode) {
  N2State& s = *n2_;
  N2State::Oracle& o = s.o;
  if (!N2OracleObjects()) return false;
  const bool created = !o.s806.image || o.s806.width != destination.width || o.s806.height != destination.height;
  if (!N2S806Ensure(destination)) return false;
  if (created || o.shadow_alias != &destination) {
    o.shadow_alias = &destination;
    o.shadow_stamped = o.shadow_synced = false;
    ++s.c.shadow_resets;
  }
#if REX_PLATFORM_ANDROID
  quest_stereo::NoteSampledViews(command_buffer, &o.s806.view, 1);
#endif
  NativeResolveConversionConstants p1{};
  p1.mode = format_mode;
  p1.flags = destination.source->fetch.swizzle;
  if (!N2AliasPass(command_buffer, o.s806.image, o.s806.view, o.s806.layout, o.s806.width, o.s806.height,
                   VK_FORMAT_R8G8B8A8_UNORM, NativeResolveConversionPipeline::Kind::kPackedDepthAlias, depth_view,
                   stencil_view, p1, "n2-s806")) {
    o.shadow_stamped = o.shadow_synced = false;
    return false;
  }
  o.shadow_stamped = true;
  o.shadow_lifetime = source.descriptor_lifetime;
  o.shadow_content = source.aspect_content;
  if (s.in_frame && s.whole) {
    // S806 twinned like 806 (else the oracle is off: a mono shadow would compare one image with both eyes): checked
    // here, after an in-frame write (the stereo layer twins an eye image at its first in-frame barrier / scope)
    if (!o.twin_checked && s.win_bits) {
      const uint32_t k806 = N2TwinKind(destination.resource.image), ks = N2TwinKind(o.s806.image);
      if (quest_n2::N2TwinCheck(k806, ks, true) != quest_n2::N2TwinState::kOk) {
        NfgLog(fmt::format("n2 oracle: S806 twin kind {} != 806's {} after an in-frame write (oracle off)", ks, k806));
        o.failed = true;
        o.shadow_synced = false;
        return false;
      }
      o.twin_checked = true;
    }
    o.shadow_synced = o.twin_checked || !s.win_bits;
  }
  ++s.c.shadow_writes;
  return true;
}

// RecordPackedDepthAlias (n2_alias_hook_), after P1's source checks and before its 806 early-out. Returns true when
// the legacy P1 must NOT run (MAT written or up to date, 806 stamped as P1 stamps it); false: the legacy P1 runs on
// (the dual write, another alias, a non-MAT frame, a failure). In order: (1) a restored 806's stale window
// (quest_n2::N2StaleFixAt), (2) the shadow S806, (3) P1' + the legacy rule (MAT frames).
bool Gta4NativeGraphicsSystem::N2MatAtAlias(VkCommandBuffer command_buffer, NativeTextureImage& destination,
                                           NativeTextureImage& source) {
  N2State& s = *n2_;
  N2State::Mat& m = s.mat;
  const uint64_t gen = destination.source ? destination.source->generation : 0;
  const auto same_stamps = [&](uint64_t lifetime, const NativeSurfaceAspectContent& content) {
    return lifetime == source.descriptor_lifetime && content.depth == source.aspect_content.depth &&
           content.stencil == source.aspect_content.stencil;
  };
  // (a frame PrepareFrameTextures did not plan keeps the legacy P1: the plan is this frame's or nothing)
  const bool mat_call = n2_mat_frame_ && s.plan_frame == s.latched_frame && &destination == s.mat_alias_img &&
                        m.alias == &destination && m.img.image && m.rview;
  const bool rename = mat_call && s.mat_d.rename && s.installed && !s.audit_fallback;
  // (1) the stale window of a restored 806 (frames that do not rename; on renamed frames MAT's writes keep
  //     stale_exact = "today's last write was in-frame" below)
  if (s.stale_gen && gen == s.stale_gen && !rename) {
    const bool changed = !same_stamps(destination.packed_source_image_lifetime, destination.packed_source_content);
    if (!s.in_frame) {
      if (changed) s.stale_exact = false;  // (today's prepare-time write: the left image only)
    } else {
      switch (quest_n2::N2StaleFixAt(true, changed, s.stale_exact)) {
        case quest_n2::N2StaleFix::kNormal:
          ++s.c.stale_normal;
          break;
        case quest_n2::N2StaleFix::kForce:
          destination.packed_source_image_lifetime = 0;  // (the legacy P1 below rewrites the window: today's bytes)
          ++s.c.stale_force;
          break;
        case quest_n2::N2StaleFix::kInexact:
        case quest_n2::N2StaleFix::kNone:
          ++s.c.stale_inexact;
          if (!(s.failed & quest_n2::kN2Mat))
            NfgLog(fmt::format("n2 mat: restored 806 window cannot be made today's (unchanged source, today's last "
                               "write at prepare time) f={} -> MAT off until gta4_quest_n2 changes",
                               s.frame));
          s.failed |= quest_n2::kN2Mat;
          break;
      }
      s.stale_gen = 0;
    }
  }
  const bool shadow_call = s.shadow_on && &destination == m.alias && m.alias;
  const bool shadow_due =
      shadow_call && !(s.o.shadow_stamped && same_stamps(s.o.shadow_lifetime, s.o.shadow_content) &&
                       s.o.shadow_alias == &destination);
  const bool neg_on = (s.bits & quest_n2::kN2Neg) && s.o.frame;
  // MAT's own early-out is P1's predicate on MAT's stamps, on every call: once MAT is in sync with 806 (warm) its
  // stamps evolve as 806's would today, so P1' writes exactly when (and where) today's P1 writes.
  bool write = false, c5 = false;
  if (mat_call) {
    const bool up_to_date = m.stamped && same_stamps(m.src_lifetime, m.src_content);
    // (a kTwin frame's in-frame call in a recorded stereo frame writes past the early-out - else a prepare-time write
    //  earlier in the frame keeps MAT untouched in-frame and never twinned; quest_n2::N2MatWrites)
    write = quest_n2::N2MatWrites(up_to_date, s.mat_d.why, s.in_frame && s.win_bits != 0, m.stereo_written);
    if (up_to_date && !write) ++s.c.p1p_early;
    if (up_to_date && write) ++s.c.twin_force;
    // c5: P1' skipped on a renamed oracle frame (MAT stale; the shadow still moves)
    if (write && neg_on && s.neg == quest_n2::kN2NegC5 && s.in_frame && rename) {
      write = false;
      c5 = s.c5_skip = true;
      ++s.c.p1p_skip_c5;
    }
  }
  if (!write && !shadow_due) {
    if (!mat_call) return false;
  }
  VkImageView depth_view = VK_NULL_HANDLE, stencil_view = VK_NULL_HANDLE;
  if ((write || shadow_due) && !N2SourceViews(command_buffer, source, depth_view, stencil_view)) {
    ++s.c.p1p_fail;
    if (rename) s.failed |= quest_n2::kN2Mat;
    return false;
  }
  const uint32_t format_mode =
      destination.source->packed_depth_source->info.format == xenos::TextureFormat::k_24_8_FLOAT ? 1u : 0u;
  if (shadow_due) {
    // c5's motion reference: S806 before the skipped call, over this frame's compare rects (MAT is stale = S806's old
    // content, so the region's diff count is 0 when they were in sync)
    if (c5 && s.o.shadow_synced && s.o.frame && !s.o.pending && m.img.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
        s.o.s806.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
      VkRect2D rect[2];
      if (N2EyeRects(command_buffer, m.img.width, m.img.height, rect)) {
        N2Compare(command_buffer, kN2RegC5Pre, m.rview, s.o.s806.view, rect, 0u, 0u, m.img.width, m.img.height,
                  VK_NULL_HANDLE, N2TwinKind(destination.resource.image) != 0);
        s.o.c5_pre = true;
      }
    }
    if (!N2ShadowWrite(command_buffer, destination, source, depth_view, stencil_view, format_mode)) {
      s.o.shadow_synced = false;
      if (!s.o.failed) NfgLog("n2 oracle: S806 shadow write failed (shadow unsynced)");
    }
  }
  if (!mat_call) return false;
  if (write) {
#if REX_PLATFORM_ANDROID
    // MAT's readers note 806's view (their quest_sampled_views); MAT is consumed here so P1' is never
    // dead-skipped as a write into an idle eye image (the nd_bcr.inc pattern).
    quest_stereo::NoteSampledViews(command_buffer, &m.rview, 1);
#endif
    NativeResolveConversionConstants constants{};
    constants.mode = format_mode;
    constants.flags = neg_on && s.neg >= quest_n2::kN2NegC1 && s.neg <= quest_n2::kN2NegC3 ? s.neg : 0u;
    if (!N2AliasPass(command_buffer, m.img.image, m.img.view, m.img.layout, m.img.width, m.img.height,
                     VK_FORMAT_R8_UNORM, NativeResolveConversionPipeline::Kind::kMatSnapshot, depth_view,
                     stencil_view, constants, "n2-mat")) {
      ++s.c.p1p_fail;
      m.stamped = false;
      if (rename) {
        s.failed |= quest_n2::kN2Mat;  // (the readers of this frame sample a stale MAT: counted, MAT off)
        NfgLog("n2 mat: P1' recording failed on a renamed frame (MAT off until the cvar changes)");
      }
      return false;
    }
    // (a damaged control write is not MAT's content: the next call rewrites it)
    m.stamped = constants.flags == 0;
    m.src_lifetime = source.descriptor_lifetime;
    m.src_content = source.aspect_content;
    m.last_in_frame = s.in_frame;
    if (s.in_frame && s.win_bits) m.stereo_written = true;  // (a recorded stereo frame: the stereo layer twinned MAT)
    // a renamed frame while a restored window waits: MAT's write is today's write (stale_exact tracks its kind)
    if (rename && s.stale_gen == gen) s.stale_exact = s.in_frame;
    ++s.c.p1p;
    if (!s.in_frame) ++s.c.p1p_norec;
    if (s.whole && s.in_frame) {
      ++s.c.p1p_whole;
      if (constants.flags == 0) s.p1p_whole = true;
    }
  }
  // The legacy P1 (quest_n2::N2MatLegacy): while warming it runs exactly as today (806's own stamps decide), and an
  // in-frame whole-eye call where MAT and 806 both write warms MAT; while live it runs only where MAT wrote a whole
  // image (a whole-eye frame / the prepare-time refresh outside the stereo frame), with 806's stamps reset so it
  // writes the same content (806's periphery stays today's for a later fallback frame).
  const bool whole_call = !s.in_frame || s.whole;
  if (quest_n2::N2MatLegacy(rename, write, whole_call)) {
    if (rename) {
      destination.packed_source_image_lifetime = 0;
    } else if (same_stamps(destination.packed_source_image_lifetime, destination.packed_source_content)) {
      ++s.c.legacy_dual;
      return false;  // (today's early-out: 806 keeps its content; no warm credit for this call)
    }
    ++s.c.legacy_dual;
    if (s.whole && s.in_frame) s.legacy_whole = true;
    return false;
  }
  if (write || c5) {
    // 806 stamped exactly as P1 stamps it (graphics_system.cpp RecordPackedDepthAlias), its pixels not written:
    // packed_source_image_lifetime = 0, so a later legacy P1 never early-outs on these stale pixels.
    destination.packed_source_content = source.aspect_content;
    destination.packed_source_image_lifetime = 0;
    destination.content = source.content;
    destination.last_write_frame = PresentStaleClock();
    destination.content_frame = source.content_frame;
    destination.last_write_kind = kPsWritePackedDepth;
    destination.quest_written_image = NativeVulkanHandleIdentity(destination.resource.image);
    destination.quest_write_source = nullptr;
    destination.aspect_content.Write(VK_IMAGE_ASPECT_COLOR_BIT, next_surface_write_serial_++,
                                     source.aspect_content.stencil.writer_serial);
    source.last_used_frame = destination.last_used_frame = active_texture_frame_;
    source.last_used_submission = destination.last_used_submission =
        submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0;
    StageNativeTextureFlightResources(source);
    StageNativeTextureFlightResources(destination);
    s.dirty_gen = gen;
  }
  ++s.c.legacy_skip;
  return true;
}

// --------------------------------------------------------------------------------------------- the frame ----
// RecordNativeFrame after NdR4FrameStart (always called: one pointer test while N2 is off).
void Gta4NativeGraphicsSystem::N2FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  if (nfg_ && nfg_->census) [[unlikely]] NfgCensusAfterR4Start(submitted_frame);
  n2_clr_frame_ = false;
  if (!n2_) [[likely]] return;
  N2State& s = *n2_;
  s.in_frame = true;
  s.frame = submitted_frame;
  s.p1p_whole = s.legacy_whole = s.c5_skip = s.clr_hit_this_frame = false;
  s.o.clr_taken = s.o.c5_pre = false;
  s.o.frame = false;
#if REX_PLATFORM_ANDROID
  s.win_bits = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr);
#else
  s.win_bits = 0;
#endif
  s.whole = !(s.win_bits & 1u) || (s.win_bits & 2u);
  // S806 counted as synced after a whole write in a frame the stereo layer did not record (win_bits
  // 0: no twin check there): a recorded stereo frame un-syncs it until its next whole stereo write checks the twin
  // (a windowed write creates S806's twin with an UNDEFINED periphery).
  if (s.win_bits && !s.o.twin_checked) s.o.shadow_synced = false;
  // A restored 806 whose first reader comes before any in-frame refresh: its window is made today's now (one in-frame
  // P1 through the hook's stale branch, inside the stereo frame, outside every scope - D5's debt (c) place).
  if (s.stale_gen && s.reader_first && s.stale_readers && !(s.mat_d.rename && s.installed && !s.audit_fallback)) {
    const auto entry = native_texture_images_.find(s.stale_gen);
    NativeTextureImage* alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
    if (alias && alias->source && alias->source->packed_depth_source) {
      ++s.c.stale_frame;
      n2_alias_hook_ = true;
      RecordPackedDepthAlias(command_buffer, *alias);
    }
    if (s.stale_gen) {
      // (the call did not reach the hook: the source checks refused it; today's P1 would not have written either -
      //  the window stays marked for the next in-frame call)
    }
  }
  if (!s.bits) return;
  // the oracle frame (one pending sample at a time)
  if ((s.bits & quest_n2::kN2Oracle) && s.oracle && !s.o.pending && !s.o.failed && ++s.o.counter % s.oracle == 0)
    s.o.frame = true;
  n2_clr_frame_ = (s.bits & quest_n2::kN2Clr) && nd_r3_ && nd_r3_->active;
  if (n2_clr_frame_) ++s.c.clr_frames;
}

// The CLR slots of a scope (the colour loadOp loop is done; before the pending-clear carry's result is final it ran:
// only attachments still LOAD are considered). Called after the carry block, right before vkCmdBeginRendering's
// VkRenderingInfo is built.
void Gta4NativeGraphicsSystem::N2ClrApply(VkCommandBuffer command_buffer, const NativeRenderingTarget& target,
                                         VkRenderingAttachmentInfo* attachments, uint32_t& no_claim_colors) {
  N2State& s = *n2_;
  const bool gbuf = std::popcount(target.color_attachment_mask) >= 3 && target.depth_stencil_attachment_active &&
                    target.width >= 1024 && !target.is_reflection && !target.uses_presenter;
  if (!gbuf || !nd_r3_ || !nd_r3_->active) return;
  NdR3State& r = *nd_r3_;
  bool any = false;
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    VkRenderingAttachmentInfo& a = attachments[index];
    if (!(target.color_attachment_mask & (1u << index)) || !a.imageView || a.loadOp != VK_ATTACHMENT_LOAD_OP_LOAD)
      continue;
    const NativeSurfaceImage* surface = target.color_surfaces[index];
    if (!surface) continue;
    ++s.c.clr_slots;
    quest_n2::N2ClrIn in;
    const auto it = r.clears.find(surface);
    std::array<float, 4> value{};
    if (it != r.clears.end()) {
      const NdR3State::KnownClear& k = it->second;
      in.record = true;
      in.serial_ok = k.serial == surface->aspect_content.color.writer_serial;
      in.image_ok = k.image == surface->resource.image;
      in.format_ok = k.format == surface->format;
      in.full = k.full;
      in.clear_frame = k.frame;
      in.exact = QuestExactClearCopyValue(k.format, surface->format, k.bits, value);
    }
    in.frame = s.frame;
    in.win_bits = s.win_bits;
    // (O-CLR compares RGBA8 UNORM codes only - other formats stay on LOAD until it covers them)
    in.verified = surface->format == VK_FORMAT_R8G8B8A8_UNORM;
    const quest_n2::N2ClrWhy why = quest_n2::N2ClrDecide(in);
    ++s.c.clr_why[size_t(why)];
    if (why != quest_n2::N2ClrWhy::kHit) continue;
    // O-CLR: on an oracle frame the slot keeps the old LOAD and its content is compared with V (the first hit slot).
    if (s.o.frame && !s.o.clr_taken) {
      s.o.clr_taken = true;
      ++s.c.or_clr_taken;
      N2ClrOracle(command_buffer, *surface, target.color_views[index], value);
      any = true;  // (the frame is a CLR frame - counted here, not added by the validator)
      continue;
    }
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    for (uint32_t ch = 0; ch < 4; ++ch) a.clearValue.color.float32[ch] = value[ch];
    no_claim_colors |= 1u << index;  // (the known clear claimed this content: the bookkeeping stays as LOAD's)
    ++s.c.clr_hit;
    any = true;
  }
  // (per FRAME, fix: counted per scope before - 22255 "hit frames" of 11870 frames in run 0602 - which inflated
  //  the validator's per-frame CLR share; an oracle frame whose first hit slot O-CLR took counts too)
  if (any && !s.clr_hit_this_frame) {
    s.clr_hit_this_frame = true;
    ++s.c.clr_hit_frames;
  }
}

// RecordNativeFrame after NdR4EndFrame (outside every scope): the census' ps41 count, the oracle compares, X6-MAT,
// MAT's warm state, the bind count.
void Gta4NativeGraphicsSystem::N2EndFrame(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  if (nfg_ && nfg_->census) [[unlikely]] NfgCensusFrameEnd(submitted_frame);
  n2_clr_frame_ = false;
  if (!n2_) [[likely]] return;
  N2State& s = *n2_;
  (void)submitted_frame;
  if (s.bits & quest_n2::kN2Mat) {
    const bool renamed = s.mat_d.rename && s.installed && !s.audit_fallback;
    if (s.o.frame) {
      const bool control = (s.bits & quest_n2::kN2Neg) && s.neg >= quest_n2::kN2NegC1 && s.neg <= quest_n2::kN2NegC5;
      const bool readers = s.mat_d.why != quest_n2::N2MatWhy::kOff && s.mat_d.why != quest_n2::N2MatWhy::kNoAlias;
      if (!s.o.shadow_synced || !s.o.shadow_alias) {
        if (readers) ++s.c.or_skip;  // (the shadow has not seen an in-frame whole-eye write yet)
      } else if (renamed) {
        N2MatOracle(command_buffer, control);
      } else if (readers && !control) {
        N2LegOracle(command_buffer);
      }
    }
    if (s.p1p_whole && s.legacy_whole) {
      if (!s.mat.warm.warm) ++s.c.warm_set;
      s.mat.warm.WholeWrite();
    }
    if (renamed) {
      s.c.bound += s.bound.size();
      if (s.bound.size() < s.readers) {
        s.c.bind_miss += s.readers - s.bound.size();
        ++s.c.bind_miss_frames;
      }
    }
    if (s.x6.state == 0 && s.x6.sampler) N2X6Record(command_buffer);
  }
  N2OracleSubmit(command_buffer);
  s.in_frame = false;
}

// RecordNativeFrame's scope exit (also early returns): nothing of the recorded frame stays set. A frame that did not
// reach N2EndFrame's submit may be rolled back: its dispatched regions (c5pre, O-CLR) are dropped, never read later.
void Gta4NativeGraphicsSystem::N2FrameExit() {
  n2_clr_frame_ = false;
  if (n2_) {
    N2State& s = *n2_;
    if (s.in_frame && !s.o.pending) {
      s.o.regions = 0;
      for (std::string& n : s.o.note) n.clear();
    }
    if (s.in_frame && s.x6.state == 1 && s.x6.frame == s.frame && s.x6.latch == s.latch_count) s.x6.state = 0;
    s.in_frame = false;
    s.o.frame = false;
  }
}

// ------------------------------------------------------------------------------------------- the oracle ----
bool Gta4NativeGraphicsSystem::N2OracleObjects() {
  N2State& s = *n2_;
  N2State::Oracle& o = s.o;
  if (o.ready) return true;
  if (o.failed || !::quest_nd::kN2ShadersSpvValid) return false;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vp ? vp->vulkan_device() : nullptr;
  if (!vulkan_device) return false;
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const auto refuse = [&](const char* why) {
    NfgLog(fmt::format("n2 oracle: compare objects refused: {} (oracle off)", why));
    o.failed = true;
    return false;
  };
  std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
  for (uint32_t b = 0; b < 3; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = 1;
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &o.set_layout) != VK_SUCCESS)
    return refuse("descriptor set layout");
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kN2CmpRegions},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kN2CmpRegions}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = kN2CmpRegions;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &o.pool) != VK_SUCCESS) return refuse("descriptor pool");
  std::array<VkDescriptorSetLayout, kN2CmpRegions> layouts{};
  layouts.fill(o.set_layout);
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = o.pool;
  allocate.descriptorSetCount = kN2CmpRegions;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, o.sets.data()) != VK_SUCCESS) return refuse("descriptor sets");
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &o.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &o.layout) != VK_SUCCESS)
    return refuse("pipeline layout");
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &o.sampler) != VK_SUCCESS) return refuse("sampler");
  const VkShaderModule module =
      ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kN2CmpSpv, sizeof(::quest_nd::kN2CmpSpv));
  if (!module) return refuse("shader module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = o.layout;
  const VkResult result = QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &o.pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    o.pipeline = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  if (!CreateNativeUploadBuffer(kN2CmpStride * kN2CmpRegions, o.result, true)) {
    o.result = NativeUploadBuffer{};
    return refuse("result buffer");
  }
  o.coherent = (vulkan_device->memory_types().host_coherent & (1u << o.result.memory_type)) != 0;
  o.ready = true;
  NfgLog("n2 oracle: compare objects ready");
  return true;
}

// S806 (the shadow of today's 806): an RGBA8 eye image twinned like 806 (else the oracle is off: a mono shadow would
// compare one image with both eyes).
bool Gta4NativeGraphicsSystem::N2S806Ensure(const NativeTextureImage& alias) {
  N2State& s = *n2_;
  nd_dr::Image& t = s.o.s806;
  if (t.image && t.width == alias.width && t.height == alias.height) return true;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vp ? vp->vulkan_device() : nullptr;
  if (!device) return false;
  if (t.image) s.retired.push_back({s.latch_count, t, VK_NULL_HANDLE});
  t = nd_dr::Image{};
  if (!nd_dr::CreateImage(device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, alias.width, alias.height, t)) {
    NfgLog("n2 oracle: S806 scratch creation failed (oracle off)");
    s.o.failed = true;
    return false;
  }
  // (run: "S806 twin kind 0 != 806's 2 (oracle off)" at creation - the stereo layer twins S806 only at its first
  //  in-frame write; the kinds are compared at the first sync instead, N2ShadowWrite)
  s.o.twin_checked = false;
  return true;
}

// One compare dispatch (n2_cmp.comp) per eye into regions r0 (left) / r0 + 1 (right). a / b: the views (layouts
// SHADER_READ_ONLY); rect: the eye's compared rect (left, right); mode bit 0: outside the rect; bit 1: O-CLR vs vcode;
// bit 2: all four codes (806 vs S806). need_right: the images are twinned (stereo) - a right eye with no twin view is
// a FAIL "unavailable" at once, not a silent skip.
void Gta4NativeGraphicsSystem::N2Compare(VkCommandBuffer command_buffer, uint32_t r0, VkImageView a, VkImageView b,
                                        const VkRect2D rect[2], uint32_t mode, uint32_t vcode, uint32_t width,
                                        uint32_t height, VkImage twin_clear, bool need_right) {
  N2State& s = *n2_;
  N2State::Oracle& o = s.o;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vp->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  VkImageView views[2][2] = {{a, b}, {VK_NULL_HANDLE, VK_NULL_HANDLE}};
#if REX_PLATFORM_ANDROID
  views[1][0] = quest_stereo::NdTwinView(a);
  views[1][1] = quest_stereo::NdTwinView(b);
#endif
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!views[eye][0] || !views[eye][1]) {
      o.note[r0 + eye] = "unavailable";
      if (eye == 1 && need_right) {
        const uint32_t kind = r0 / 2;
        ++s.c.or_unavail;
        quest_n2::N2Tally* t = kind == 0 ? &s.c.or_mat : kind == 1 ? &s.c.or_per : kind == 2 ? &s.c.or_clr
                               : kind == 4 ? &s.c.or_leg : nullptr;
        if (t) t->Add(quest_n2::kVFail);
        NfgLog(fmt::format("n2 region{}-sample f={} eye=R verdict=FAIL note=unavailable (no twin view)", r0 + 1,
                           s.frame));
        const bool control = (s.bits & quest_n2::kN2Neg) && s.neg;
        if (!control && t) s.failed |= kind == 2 ? quest_n2::kN2Clr : quest_n2::kN2Mat;
      }
      continue;
    }
    const uint32_t region = r0 + eye;
    std::array<VkDescriptorImageInfo, 2> images{};
    for (uint32_t i = 0; i < 2; ++i) {
      images[i].sampler = o.sampler;
      images[i].imageView = views[eye][i];
      images[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    const VkDescriptorBufferInfo buffer{o.result.buffer, VkDeviceSize(region) * kN2CmpStride, kN2CmpStride};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (uint32_t w = 0; w < 3; ++w) {
      writes[w].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[w].dstSet = o.sets[region];
      writes[w].dstBinding = w;
      writes[w].descriptorCount = 1;
      if (w == 2) {
        writes[w].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[w].pBufferInfo = &buffer;
      } else {
        writes[w].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[w].pImageInfo = &images[w];
      }
    }
    dfn.vkUpdateDescriptorSets(vulkan_device->device(), uint32_t(writes.size()), writes.data(), 0, nullptr);
    const VkDeviceSize base = VkDeviceSize(region) * kN2CmpStride;
    dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base, 2 * 4, 0u);
    dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base + 2 * 4, 3 * 4, 0xFFFFFFFFu);  // first, min x, min y
    dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base + 5 * 4, kN2CmpStride - 5 * 4, 0u);
    VkMemoryBarrier fill{};
    fill.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fill.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                             &fill, 0, nullptr, 0, nullptr);
    // c4: MAT's right twin cleared (a twin-only transfer) right before the right eye's compare (the left dispatch
    // above flushed the queued right-eye replays first, so the clear lands after P1''s replay).
    if (eye == 1 && twin_clear) {
      const VkClearColorValue zero{};
      const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      NdLaBarrier(dfn, command_buffer, twin_clear, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      dfn.vkCmdClearColorImage(command_buffer, twin_clear, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
      NdLaBarrier(dfn, command_buffer, twin_clear, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
    const VkRect2D& rc = rect[eye];
    const int32_t push[8] = {rc.offset.x, rc.offset.y, rc.offset.x + int32_t(rc.extent.width),
                             rc.offset.y + int32_t(rc.extent.height), int32_t(mode), int32_t(width),
                             int32_t(height), int32_t(vcode)};
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline);
    dfn.vkCmdPushConstants(command_buffer, o.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.layout, 0, 1, &o.sets[region], 0,
                                nullptr);
    dfn.vkCmdDispatch(command_buffer, (width + 7) / 8, (height + 7) / 8, 1);
    const uint64_t in_rect = uint64_t(rc.extent.width) * rc.extent.height;
    o.expect[region] = (mode & 1u) ? uint64_t(width) * height - in_rect : in_rect;
    o.regions |= 1u << region;
    o.note[region].clear();
  }
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
}

// The eye rects of this frame: the windows (NfgEyeWindow) on a windowed frame, else the whole image.
bool Gta4NativeGraphicsSystem::N2EyeRects(VkCommandBuffer command_buffer, uint32_t width, uint32_t height,
                                         VkRect2D rect[2], bool* windowed) const {
  const N2State& s = *n2_;
  (void)command_buffer;
  // (fix: the FRAME's windows, not quest_stereo::NfgEyeWindow's last begun scope - O-CLR runs before the G-buffer
  //  scope begins and never sampled; quest_n2::N2FrameRects)
  float offset[4] = {}, fl[4] = {}, fr[4] = {};
  bool fractions = false;
#if REX_PLATFORM_ANDROID
  if (!s.whole) fractions = quest_stereo::NdEyeClipInfo(offset, fl, fr);
#endif
  quest_n2::N2Rect r[2];
  const quest_n2::N2RectSource src =
      quest_n2::N2FrameRects(s.whole, fractions ? fl : nullptr, fractions ? fr : nullptr, width, height, r);
  for (uint32_t eye = 0; eye < 2; ++eye) rect[eye] = VkRect2D{{r[eye].x, r[eye].y}, {r[eye].w, r[eye].h}};
  if (windowed) *windowed = src == quest_n2::N2RectSource::kWindow;
  return src != quest_n2::N2RectSource::kNone;
}

// O-MAT-img on a renamed frame (N2EndFrame, outside every scope): MAT.r vs the shadow S806.b - in the window (whole
// eye on whole-eye frames), plus the periphery (outside the window) on every sampled windowed frame of a clean run.
// Control runs: the window / whole regions only (c4 clears MAT's right twin before the right eye's compare).
void Gta4NativeGraphicsSystem::N2MatOracle(VkCommandBuffer command_buffer, bool control) {
  N2State& s = *n2_;
  N2State::Oracle& o = s.o;
  N2State::Mat& m = s.mat;
  if (!N2OracleObjects() || !m.rview || !m.img.image || m.img.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
      o.s806.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || !o.shadow_alias) {
    ++s.c.or_skip;
    return;
  }
  VkRect2D rect[2];
  if (!N2EyeRects(command_buffer, m.img.width, m.img.height, rect)) {
    ++s.c.or_skip;
    return;
  }
  const bool need_right = N2TwinKind(o.shadow_alias->resource.image) != 0;
  VkImage twin = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  if ((s.bits & quest_n2::kN2Neg) && s.neg == quest_n2::kN2NegC4) twin = quest_stereo::RightEye(m.img.image);
  if (twin == m.img.image) twin = VK_NULL_HANDLE;  // (layered twins: not a twin-only image; c4 not run)
#endif
  N2Compare(command_buffer, kN2RegMat, m.rview, o.s806.view, rect, 0u, 0u, m.img.width, m.img.height, twin, need_right);
  if (twin) m.stamped = false;  // (the right twin is damaged: P1' rewrites MAT on the next call)
  if (!control && !s.whole)
    N2Compare(command_buffer, kN2RegPer, m.rview, o.s806.view, rect, 1u, 0u, m.img.width, m.img.height,
              VK_NULL_HANDLE, need_right);
  o.neg = (s.bits & quest_n2::kN2Neg) ? s.neg : 0u;
}

// The legacy check on a frame whose readers read the real 806 (refused / warming / no_x6 / audit fallback / restore
// frames): 806 vs the shadow S806, all four codes, the whole image, both eyes - catches a stale window after a restore
// and any other 806 difference from today's.
void Gta4NativeGraphicsSystem::N2LegOracle(VkCommandBuffer command_buffer) {
  N2State& s = *n2_;
  N2State::Oracle& o = s.o;
  const NativeTextureImage* alias = o.shadow_alias;
  if (!N2OracleObjects() || !alias || alias != s.mat.alias || alias->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
      !alias->resource.view || o.s806.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    ++s.c.or_skip;
    return;
  }
  const VkRect2D whole[2] = {VkRect2D{{0, 0}, {alias->width, alias->height}},
                             VkRect2D{{0, 0}, {alias->width, alias->height}}};
  N2Compare(command_buffer, kN2RegLeg, alias->resource.view, o.s806.view, whole, 4u, 0u, alias->width, alias->height,
            VK_NULL_HANDLE, N2TwinKind(alias->resource.image) != 0);
  o.neg = 0;
}

// O-CLR (the slot keeps LOAD on this oracle frame): `surface` (COLOR_ATTACHMENT after TransitionRenderingTarget) is
// compared with V over the eye windows, both eyes, then returned to its attachment layout. RGBA8 surfaces only (CLR
// hits nothing else: N2ClrIn::verified).
void Gta4NativeGraphicsSystem::N2ClrOracle(VkCommandBuffer command_buffer, const NativeSurfaceImage& surface,
                                          VkImageView view, const std::array<float, 4>& value) {
  N2State& s = *n2_;
  if (surface.format != VK_FORMAT_R8G8B8A8_UNORM || !view || !N2OracleObjects()) {
    ++s.c.or_skip;
    ++s.c.or_clr_skip;
    return;
  }
  VkRect2D rect[2];
  bool windowed = false;
  if (!N2EyeRects(command_buffer, surface.width, surface.height, rect, &windowed)) {
    ++s.c.or_skip;
    ++s.c.or_clr_skip;
    return;
  }
  // (the rect source is counted and noted on the sample lines - a run whose O-CLR compared only whole-eye frames
  //  never covered the windowed rects)
  ++(windowed ? s.c.or_clr_win : s.c.or_clr_whole);
  uint32_t vcode = 0;
  for (uint32_t ch = 0; ch < 4; ++ch) vcode |= uint32_t(quest_n2::N2Unorm8(value[ch])) << (8 * ch);
  if ((s.bits & quest_n2::kN2Neg) && s.neg == quest_n2::kN2NegClr)
    vcode = (vcode & ~0xFFu) | ((vcode + 1u) & 0xFFu);  // the control: V + 1 code in R must FAIL
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vp->vulkan_device()->functions();
  const VkImageLayout attachment_layout = surface.layout;  // (COLOR_ATTACHMENT after the transition; GENERAL: gb_sysmem)
  NdLaBarrier(dfn, command_buffer, surface.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              attachment_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  N2Compare(command_buffer, kN2RegClr, view, view, rect, 2u, vcode, surface.width, surface.height, VK_NULL_HANDLE,
            N2TwinKind(surface.resource.image) != 0);
  for (uint32_t eye = 0; eye < 2; ++eye)
    if (s.o.note[kN2RegClr + eye].empty()) s.o.note[kN2RegClr + eye] = windowed ? "rect=window" : "rect=whole";
  NdLaBarrier(dfn, command_buffer, surface.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, attachment_layout,
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT);
  s.o.neg = (s.bits & quest_n2::kN2Neg) ? s.neg : 0u;
}

// N2EndFrame: the dispatched regions become the pending sample - a COMPUTE -> HOST barrier on the result buffer, read
// after the slot's fence (N2OnSlotCompleted).
void Gta4NativeGraphicsSystem::N2OracleSubmit(VkCommandBuffer command_buffer) {
  N2State& s = *n2_;
  N2State::Oracle& o = s.o;
  if (!o.regions || o.pending) return;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vp->vulkan_device()->functions();
  VkBufferMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = o.result.buffer;
  host.offset = 0;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                           nullptr, 1, &host, 0, nullptr);
  o.pending = true;
  o.pending_slot = active_frame_slot_;
  o.pending_latch = s.latch_count;
  o.pending_frame = s.frame;
}

void Gta4NativeGraphicsSystem::N2OnSlotCompleted(uint32_t slot) {
  if (!n2_) [[likely]] return;
  N2State& s = *n2_;
  N2X6Judge(slot);
  N2State::Oracle& o = s.o;
  if (!o.pending || slot != o.pending_slot || s.latch_count == o.pending_latch || !o.result.mapping) return;
  o.pending = false;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vp->vulkan_device();
  if (!o.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.result.memory;
    range.size = VK_WHOLE_SIZE;
    device->functions().vkInvalidateMappedMemoryRanges(device->device(), 1, &range);
  }
  static constexpr const char* kRegion[5] = {"mat_img", "mat_per", "clr", "c5pre", "leg"};
  std::array<std::array<uint32_t, kN2CmpWords>, kN2CmpRegions> v{};
  for (uint32_t region = 0; region < kN2CmpRegions; ++region)
    if (o.regions & (1u << region))
      std::memcpy(v[region].data(), o.result.mapping + VkDeviceSize(region) * kN2CmpStride, sizeof(v[region]));
  for (uint32_t region = 0; region < kN2CmpRegions; ++region) {
    if (!(o.regions & (1u << region))) continue;
    const uint32_t eye = region & 1u, kind = region / 2;
    const uint64_t diffs = v[region][0], px = v[region][1];
    // (a dispatch that ran short must not read as a match: compared < expected counts as a FAIL class "short")
    const bool complete = px == o.expect[region];
    uint32_t neg = o.neg;
    if (kind == 2) neg = neg == quest_n2::kN2NegClr ? quest_n2::kN2NegC1 : 0u;  // (O-CLR's control: any diff = OK)
    else if (kind != 0) neg = 0;                                                 // (periphery / leg / c5pre: none)
    // c5's motion: S806's histogram before the skipped call (c5pre) vs after it (this region), the same rect
    bool motion = false;
    if (kind == 0 && neg == quest_n2::kN2NegC5 && (o.regions & (1u << (kN2RegC5Pre + eye))))
      motion = quest_n2::N2HistMoved(v[kN2RegC5Pre + eye].data() + 8, v[region].data() + 8);
    quest_n2::N2Verdict verdict =
        quest_n2::N2MatImgVerdict(neg, eye, diffs, px, v[region].data() + 8, motion);
    if (!complete && px && verdict == quest_n2::kVPass) verdict = quest_n2::kVFail;
    quest_n2::N2Tally* t = kind == 0 ? &s.c.or_mat : kind == 1 ? &s.c.or_per : kind == 2 ? &s.c.or_clr
                           : kind == 4 ? &s.c.or_leg : nullptr;  // (c5pre: logged, not tallied)
    if (t) t->Add(verdict);
    uint32_t s3 = v[region][8 + 3], s128 = 0;
    for (uint32_t k = 128; k < 256; ++k) s128 += v[region][8 + k];
    const auto xy = [](uint32_t key) {
      return key == 0xFFFFFFFFu ? std::string("-") : fmt::format("{},{}", key & 0xFFFFu, key >> 16);
    };
    NfgLog(fmt::format("n2 {}-sample f={} eye={} px={}/{} diff={} first={} bbox={},{},{},{} neg={} hist[s3,gate]={},{} "
                       "motion={} verdict={}{}",
                       kRegion[kind], o.pending_frame, eye ? "R" : "L", px, o.expect[region], diffs, xy(v[region][2]),
                       v[region][3] == 0xFFFFFFFFu ? -1 : int64_t(v[region][3]),
                       v[region][4] == 0xFFFFFFFFu ? -1 : int64_t(v[region][4]), v[region][5], v[region][6], o.neg, s3,
                       s128, motion ? 1 : 0, kind == 3 ? (diffs ? "PRE_DIFF" : "PRE_SYNC") : quest_n2::kVerdictNames[verdict],
                       o.note[region].empty() ? "" : " note=" + o.note[region]));
    // an O-MAT / legacy FAIL (not a control run) latches MAT off until the cvar changes, an O-CLR FAIL CLR
    if (verdict == quest_n2::kVFail && !o.neg && (kind == 0 || kind == 1 || kind == 4) &&
        !(s.failed & quest_n2::kN2Mat)) {
      s.failed |= quest_n2::kN2Mat;
      NfgLog(fmt::format("n2 mat: {} FAIL -> MAT off until gta4_quest_n2 changes", kRegion[kind]));
    }
    if (verdict == quest_n2::kVFail && !o.neg && kind == 2 && !(s.failed & quest_n2::kN2Clr)) {
      s.failed |= quest_n2::kN2Clr;
      NfgLog("n2 clr: O-CLR FAIL -> CLR off until gta4_quest_n2 changes");
    }
  }
  o.regions = 0;
}

// ------------------------------------------------------------------------------------------------ X6-MAT ----
// Once per process, the first frame with MAT latched and a renamed reader's sampler known (N2EndFrame, outside every
// scope): n2_x6_ps.glsl samples a 256 x 4 RGBA8 (B = s) and R8 ({R,R,R,R}: s, row 3 s ^ 1) image with that sampler,
// implicit LOD + Bias (rows 1 / 2: +1 / -1) and RelaxedPrecision into an R32G32B32A32_UINT target copied to a host
// buffer; N2X6Judge reads it after the slot's fence. Not eye images (no twin, one draw).
bool Gta4NativeGraphicsSystem::N2X6Objects() {
  N2State& s = *n2_;
  N2State::X6& x = s.x6;
  if (x.pipeline) return true;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vp ? vp->vulkan_device() : nullptr;
  if (!vulkan_device || !::quest_nd::kN2ShadersSpvValid) return false;
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  if (!nd_dr::CreateImage(vulkan_device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 256, 4, x.rgba) ||
      !nd_dr::CreateImage(vulkan_device, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 256, 4, x.r8) ||
      !nd_dr::CreateImage(vulkan_device, VK_FORMAT_R32G32B32A32_UINT, VK_IMAGE_ASPECT_COLOR_BIT, 256, 4, x.out))
    return false;
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = x.r8.image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = VK_FORMAT_R8_UNORM;
  vi.components = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R};
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (dfn.vkCreateImageView(device, &vi, nullptr, &x.r8view) != VK_SUCCESS) {
    x.r8view = VK_NULL_HANDLE;
    return false;
  }
  if (!CreateNativeUploadBuffer(kN2X6Size, x.buf, true) || !x.buf.mapping) {
    x.buf = NativeUploadBuffer{};
    return false;
  }
  x.coherent = (vulkan_device->memory_types().host_coherent & (1u << x.buf.memory_type)) != 0;
  // the texels: RGBA8 (255 - s, s ^ 0x55, s, 0x7F) on every row; R8 s on rows 0..2, s ^ 1 on row 3 (the control)
  for (uint32_t y = 0; y < 4; ++y)
    for (uint32_t sx = 0; sx < 256; ++sx) {
      uint8_t* p = x.buf.mapping + kN2X6Rgba + (y * 256 + sx) * 4;
      p[0] = uint8_t(255 - sx);
      p[1] = uint8_t(sx ^ 0x55u);
      p[2] = uint8_t(sx);
      p[3] = 0x7F;
      x.buf.mapping[kN2X6R8 + y * 256 + sx] = uint8_t(y == 3 ? sx ^ 1u : sx);
    }
  if (!x.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = x.buf.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkFlushMappedMemoryRanges(device, 1, &range);
  }
  std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
  for (uint32_t b = 0; b < 2; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = 1;
    bindings[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = 2;
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &x.set_layout) != VK_SUCCESS) return false;
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &x.pool) != VK_SUCCESS) return false;
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = x.pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &x.set_layout;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &x.set) != VK_SUCCESS) return false;
  const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &x.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &x.layout) != VK_SUCCESS) return false;
  const VkShaderModule vs = ui::vulkan::util::CreateShaderModule(vulkan_device, fullscreen_cw_vs, sizeof(fullscreen_cw_vs));
  const VkShaderModule fs =
      ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kN2X6PsSpv, sizeof(::quest_nd::kN2X6PsSpv));
  if (!vs || !fs) {
    if (vs) dfn.vkDestroyShaderModule(device, vs, nullptr);
    if (fs) dfn.vkDestroyShaderModule(device, fs, nullptr);
    return false;
  }
  std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
  for (auto& st : stages) {
    st.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st.pName = "main";
  }
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fs;
  VkPipelineVertexInputStateCreateInfo vertex_input{};
  vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  VkPipelineInputAssemblyStateCreateInfo input_assembly{};
  input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport_state{};
  viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewport_state.viewportCount = 1;
  viewport_state.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rasterization{};
  rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rasterization.polygonMode = VK_POLYGON_MODE_FILL;
  rasterization.cullMode = VK_CULL_MODE_NONE;
  rasterization.frontFace = VK_FRONT_FACE_CLOCKWISE;
  rasterization.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{};
  multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo color_blend{};
  color_blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  color_blend.attachmentCount = 1;
  color_blend.pAttachments = &blend_attachment;
  VkPipelineDepthStencilStateCreateInfo depth_stencil{};
  depth_stencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  const std::array<VkDynamicState, 2> dynamic_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic_state{};
  dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamic_state.dynamicStateCount = uint32_t(dynamic_states.size());
  dynamic_state.pDynamicStates = dynamic_states.data();
  const VkFormat out_format = VK_FORMAT_R32G32B32A32_UINT;
  VkPipelineRenderingCreateInfo rendering_info{};
  rendering_info.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
  rendering_info.colorAttachmentCount = 1;
  rendering_info.pColorAttachmentFormats = &out_format;
  VkGraphicsPipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipeline_info.pNext = &rendering_info;
  pipeline_info.stageCount = uint32_t(stages.size());
  pipeline_info.pStages = stages.data();
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterization;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pDepthStencilState = &depth_stencil;
  pipeline_info.pColorBlendState = &color_blend;
  pipeline_info.pDynamicState = &dynamic_state;
  pipeline_info.layout = x.layout;
  // HCH X9: the renderer's persistent cache (exact; debug.gta4.pipe_cache_fix 0 = null)
  const VkPipelineCache shared_cache = QuestNdSharedCache();
  const VkResult result =
      dfn.vkCreateGraphicsPipelines(device, shared_cache, 1, &pipeline_info, nullptr, &x.pipeline);
  QuestNdSharedCacheUsed(shared_cache, result);
  dfn.vkDestroyShaderModule(device, vs, nullptr);
  dfn.vkDestroyShaderModule(device, fs, nullptr);
  if (result != VK_SUCCESS) {
    x.pipeline = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

void Gta4NativeGraphicsSystem::N2X6Record(VkCommandBuffer command_buffer) {
  N2State& s = *n2_;
  N2State::X6& x = s.x6;
  if (!N2X6Objects()) {
    x.state = 3;
    s.failed |= quest_n2::kN2Mat;
    NfgLog("n2 x6 verdict=FAIL note=objects (X6-MAT could not be built: MAT never renames; MAT off)");
    return;
  }
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vp->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  // uploads: both sources UNDEFINED -> TRANSFER_DST -> copy -> SHADER_READ_ONLY; the target -> COLOR_ATTACHMENT
  for (nd_dr::Image* img : {&x.rgba, &x.r8})
    NdLaBarrier(dfn, command_buffer, img->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {256, 4, 1};
  copy.bufferOffset = kN2X6Rgba;
  dfn.vkCmdCopyBufferToImage(command_buffer, x.buf.buffer, x.rgba.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  copy.bufferOffset = kN2X6R8;
  dfn.vkCmdCopyBufferToImage(command_buffer, x.buf.buffer, x.r8.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  for (nd_dr::Image* img : {&x.rgba, &x.r8})
    NdLaBarrier(dfn, command_buffer, img->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, x.out.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  std::array<VkDescriptorImageInfo, 2> images{};
  images[0] = {x.sampler, x.rgba.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  images[1] = {x.sampler, x.r8view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  std::array<VkWriteDescriptorSet, 2> writes{};
  for (uint32_t w = 0; w < 2; ++w) {
    writes[w].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[w].dstSet = x.set;
    writes[w].dstBinding = w;
    writes[w].descriptorCount = 1;
    writes[w].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[w].pImageInfo = &images[w];
  }
  dfn.vkUpdateDescriptorSets(vulkan_device->device(), 2, writes.data(), 0, nullptr);
  VkRenderingAttachmentInfo attachment{};
  attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  attachment.imageView = x.out.view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{};
  rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  rendering.renderArea.extent = {256, 4};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &attachment;
  dfn.vkCmdBeginRendering(command_buffer, &rendering);
  const VkViewport viewport{0.0f, 0.0f, 256.0f, 4.0f, 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {256, 4}};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, x.pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, x.layout, 0, 1, &x.set, 0, nullptr);
  const float push[4] = {256.0f, 4.0f, 1.0f, -1.0f};
  dfn.vkCmdPushConstants(command_buffer, x.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, "n2-x6");
#endif
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  dfn.vkCmdEndRendering(command_buffer);
  NdLaBarrier(dfn, command_buffer, x.out.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  copy.bufferOffset = kN2X6Out;
  dfn.vkCmdCopyImageToBuffer(command_buffer, x.out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x.buf.buffer, 1, &copy);
  VkBufferMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = x.buf.buffer;
  host.offset = kN2X6Out;
  host.size = kN2X6Size - kN2X6Out;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                           1, &host, 0, nullptr);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  x.state = 1;
  x.slot = active_frame_slot_;
  x.latch = s.latch_count;
  x.frame = s.frame;
  NfgLog(fmt::format("n2 x6 recorded f={} (the readers' sampler, Bias 0 / +1 / -1, RelaxedPrecision)", s.frame));
}

// After the slot's fence: quest_n2::N2X6Judge over the 256 x 4 result. PASS with CONTROL_OK lets MAT rename
// (N2MatFrame::x6_ok); anything else latches MAT off.
void Gta4NativeGraphicsSystem::N2X6Judge(uint32_t slot) {
  N2State& s = *n2_;
  N2State::X6& x = s.x6;
  if (x.state != 1 || slot != x.slot || s.latch_count == x.latch || !x.buf.mapping) return;
  if (!x.coherent) {
    auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* device = vp->vulkan_device();
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = x.buf.memory;
    range.size = VK_WHOLE_SIZE;
    device->functions().vkInvalidateMappedMemoryRanges(device->device(), 1, &range);
  }
  const uint8_t* base = x.buf.mapping + kN2X6Out;
  const quest_n2::N2X6Result r = quest_n2::N2X6Judge(
      [&](uint32_t tx, uint32_t ty) {
        std::array<uint32_t, 4> t{};
        std::memcpy(t.data(), base + (ty * 256 + tx) * 16, 16);
        return t;
      },
      quest_n2::N2X6Code);
  x.state = r.pass && r.control_ok ? 2 : 3;
  std::string first = "-";
  if (r.first_bad >= 0) {
    std::array<uint32_t, 4> t{};
    std::memcpy(t.data(), base + uint32_t(r.first_bad) * 16, 16);
    first = fmt::format("x{}y{}:{:08X}/{:08X},g{}/{}", r.first_bad % 256, r.first_bad / 256, t[0], t[1], t[2], t[3]);
  }
  NfgLog(fmt::format("n2 x6 f={} verdict={} bad={} code_bad={} first={} control={} control_same={} -> {}", x.frame,
                     r.pass ? "PASS" : "FAIL", r.bad, r.code_bad, first, r.control_ok ? "CONTROL_OK" : "CONTROL_BLIND",
                     r.control_same, x.state == 2 ? "MAT may rename" : "MAT off until gta4_quest_n2 changes"));
  if (x.state != 2) s.failed |= quest_n2::kN2Mat;
}

// NfgOnSlotCompleted: the frame's GPU time (N0's bracket) into N2's own trip. A trip only records the bits it drops;
// the next N2Latch refuses them (CompleteSecondaryNativeFrameSlot can run inside RecordNativeFrame, so clearing
// n2_bits_ / n2_clr_feed_ / g_nd_r3_n2_loads here would half-apply a frame's latched decisions).
void Gta4NativeGraphicsSystem::N2OnFrameGpu(double ms) {
  N2State& s = *n2_;
  ++s.c.gpu_n;
  s.c.gpu_sum += ms;
  s.gpu_max = std::max(s.gpu_max, ms);
  if (!(s.bits & quest_n2::kN2Work) || s.tripped) return;
  if (!s.trip.Feed(ms)) return;
  ++s.c.trips;
  s.tripped = s.cvar;
  NfgLog(fmt::format("n2 trip: frame GPU {:.2f} ms (median {:.2f} ms, floor {:.0f} ms, abs {:.0f} ms) -> bits {:#x} "
                     "({}) dropped from the next frame until gta4_quest_n2 changes",
                     ms, s.trip.last_median, s.trip.floor_ms, s.trip.abs_ms, s.bits, quest_n2::N2BitsText(s.bits)));
}

void Gta4NativeGraphicsSystem::N2WindowReset() {
  if (!n2_) return;
  N2State& s = *n2_;
  s.w0 = s.c;
  s.gpu_max = 0.0;
  s.p2_other.Reset();  // (G4-A: window-only, like the deltas)
  s.p2_smp_bits = 0;
  s.c.plan_ns_max = 0;
}

void Gta4NativeGraphicsSystem::N2Log(double seconds) {
  N2State& s = *n2_;
  if (!s.bits && !s.last_logged && !s.cvar) {
    N2WindowReset();
    return;
  }
  s.last_logged = s.bits;
  const N2State::Counters& c = s.c;
  const N2State::Counters& w = s.w0;
  const auto d = [](uint64_t a, uint64_t b) { return a - b; };
  std::string refused;
  for (uint32_t r = 0; r < quest_n2::kRfCount; ++r)
    if (s.refused[r]) refused += fmt::format("{}{}:{:#x}", refused.empty() ? "" : ",", quest_n2::kRefuseNames[r], s.refused[r]);
  std::string mat_why, p2_why, clr_why;
  for (size_t i = 0; i < c.mat_why.size(); ++i)
    if (const uint64_t x = c.mat_why[i] - w.mat_why[i])
      mat_why += fmt::format("{}{}:{}", mat_why.empty() ? "" : ",", quest_n2::kMatWhyNames[i], x);
  for (size_t i = 0; i < c.p2_why.size(); ++i)
    if (const uint64_t x = c.p2_why[i] - w.p2_why[i])
      p2_why += fmt::format("{}{}:{}", p2_why.empty() ? "" : ",", quest_n2::kP2WhyNames[i], x);
  for (size_t i = 0; i < c.clr_why.size(); ++i)
    if (const uint64_t x = c.clr_why[i] - w.clr_why[i])
      clr_why += fmt::format("{}{}:{}", clr_why.empty() ? "" : ",", quest_n2::kClrWhyNames[i], x);
  // The census block, only in windows where the census planned (the line above stays as before)
  std::string p2t;
  if (c.p2t_plans != w.p2t_plans) {
    std::string why, touch;
    for (size_t i = 0; i < c.p2t_why.size(); ++i)
      if (const uint64_t x = c.p2t_why[i] - w.p2t_why[i])
        why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_n2::kP2WhyNames[i], x);
    for (size_t i = 0; i < c.p2t_touch.size(); ++i)
      touch += fmt::format("{}{}", i ? "," : "", c.p2t_touch[i] - w.p2t_touch[i]);
    // (ps10[...] only with gta4_quest_n2_p2_track bit 2 - with 1 the block is today's)
    const std::string ps10 =
        s.p2_track_ps10 ? fmt::format(" ps10[plans={} readers={} would={} p7_before={}]",
                                      c.p2t_ps10_plans - w.p2t_ps10_plans, c.p2t_ps10_readers - w.p2t_ps10_readers,
                                      c.p2t_ps10_would - w.p2t_ps10_would, c.p2t_p7_before - w.p2t_p7_before)
                        : std::string();
    p2t = fmt::format(" p2t[plans={} why={} touch[768,p7,attach,resolve,handoff]={} miss={} lost={}{}]",
                      c.p2t_plans - w.p2t_plans, why.empty() ? "-" : why, touch, c.p2t_miss - w.p2t_miss,
                      c.p2t_lost - w.p2t_lost, ps10);
  }
  const uint64_t frames = d(c.frames, w.frames);
  const uint64_t live_frames = d(c.mat_live, w.mat_live);
  const double fpf = frames ? double(frames) : 1.0;
  const uint64_t gpu_n = d(c.gpu_n, w.gpu_n);
  const uint64_t plans = d(c.plans, w.plans);
  static constexpr const char* kX6[4] = {"none", "pending", "PASS", "FAIL"};
  NfgLog(fmt::format(
      "n2 bits={:#x} ({}) cvar={:#x} s={:.1f} f={} live[mat,p2,hdr,clr,x2]={},0,{},{},0 refused[{}] mat_frames={} "
      "mat_warm={} mat_dual={} mat_why[{}] p1p=rec:{},early:{},whole:{},norec:{},skip_c5:{},fail:{} "
      "legacy=dual:{},skip:{},restored:{} view_taken={} warm=set:{},lost:{} mat_created={} mat_failed={} readers_pf={:.1f} "
      "bound_pf={:.1f} bind_miss={} bind_miss_frames={} p2_lazy=0 p2_rec[w,prechange,ps41,refuse]=0,0,0,0 "
      "p2_win_change=0 p7_owner[r4,n2]=0,0 p2_plan[{}] p2_plans={} p2_ps41_excl={} hdr_frames={} "
      "clr[frames,slots,hit,hit_frames]={},{},{},{} clr_why[{}] oracle[{};{};{};{}] or_skip={} or_unavail={} neg={} "
      "trips={} gpu_ms={:.2f}/{:.2f} n={} plan_us={:.0f}/{:.0f} x6={} "
      "stale=restored:{},normal:{},force:{},frame:{},inexact:{},pending:{} audit=slots:{},bad:{},fallback:{} "
      "shadow=sync:{},writes:{},resets:{} mat_twin=frames:{},done:{},force:{} "
      "or_clr=taken:{},skip:{},win:{},whole:{} p2_other={} p2_smp_bits={:#x} p2_live={}",
      s.bits, quest_n2::N2BitsText(s.bits), s.cvar, seconds, frames, live_frames, d(c.hdr_frames, w.hdr_frames),
      d(c.clr_hit_frames, w.clr_hit_frames), refused.empty() ? "-" : refused, d(c.mat_frames, w.mat_frames),
      s.mat.warm.warm ? 1 : 0, d(c.mat_warming, w.mat_warming), mat_why.empty() ? "-" : mat_why, d(c.p1p, w.p1p),
      d(c.p1p_early, w.p1p_early), d(c.p1p_whole, w.p1p_whole), d(c.p1p_norec, w.p1p_norec),
      d(c.p1p_skip_c5, w.p1p_skip_c5), d(c.p1p_fail, w.p1p_fail), d(c.legacy_dual, w.legacy_dual),
      d(c.legacy_skip, w.legacy_skip), d(c.restored, w.restored), d(c.view_taken, w.view_taken), d(c.warm_set, w.warm_set),
      d(c.warm_lost, w.warm_lost), d(c.mat_created, w.mat_created), d(c.mat_failed, w.mat_failed),
      double(d(c.readers, w.readers)) / fpf, double(d(c.bound, w.bound)) / fpf, d(c.bind_miss, w.bind_miss),
      d(c.bind_miss_frames, w.bind_miss_frames), p2_why.empty() ? "-" : p2_why, d(c.p2_plans, w.p2_plans),
      d(c.p2_ps41_excl, w.p2_ps41_excl), d(c.hdr_frames, w.hdr_frames), d(c.clr_frames, w.clr_frames),
      d(c.clr_slots, w.clr_slots), d(c.clr_hit, w.clr_hit), d(c.clr_hit_frames, w.clr_hit_frames),
      clr_why.empty() ? "-" : clr_why, c.or_mat.Minus(w.or_mat).Text("mat_img"),
      c.or_per.Minus(w.or_per).Text("mat_per"), c.or_leg.Minus(w.or_leg).Text("leg"),
      c.or_clr.Minus(w.or_clr).Text("clr"), d(c.or_skip, w.or_skip), d(c.or_unavail, w.or_unavail),
      (s.bits & quest_n2::kN2Neg) ? s.neg : 0u, d(c.trips, w.trips),
      gpu_n ? (c.gpu_sum - w.gpu_sum) / double(gpu_n) : 0.0, s.gpu_max, gpu_n,
      plans ? double(d(c.plan_ns, w.plan_ns)) / double(plans) / 1000.0 : 0.0, double(c.plan_ns_max) / 1000.0,
      kX6[s.x6.state & 3u], d(c.restored, w.restored), d(c.stale_normal, w.stale_normal),
      d(c.stale_force, w.stale_force), d(c.stale_frame, w.stale_frame), d(c.stale_inexact, w.stale_inexact),
      s.stale_gen ? 1 : 0, d(c.slot_checked, w.slot_checked), d(c.slot_bad, w.slot_bad),
      d(c.audit_fallback, w.audit_fallback), s.o.shadow_synced ? 1 : 0, d(c.shadow_writes, w.shadow_writes),
      d(c.shadow_resets, w.shadow_resets), d(c.twin_frames, w.twin_frames), d(c.twin_done, w.twin_done),
      d(c.twin_force, w.twin_force), d(c.or_clr_taken, w.or_clr_taken), d(c.or_clr_skip, w.or_clr_skip),
      d(c.or_clr_win, w.or_clr_win), d(c.or_clr_whole, w.or_clr_whole), s.p2_other.Text(), s.p2_smp_bits,
      s.p2_live) + p2t);
  N2WindowReset();
}

void Gta4NativeGraphicsSystem::N2Release() {
  if (!n2_) return;
  N2State& s = *n2_;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vp ? vp->vulkan_device() : nullptr;
  if (device) {
    const auto& dfn = device->functions();
    const VkDevice dev = device->device();
    for (N2State::Retired& r : s.retired) {
      if (r.rview) dfn.vkDestroyImageView(dev, r.rview, nullptr);
      nd_dr::DestroyImage(device, r.img);
    }
    if (s.mat.rview) dfn.vkDestroyImageView(dev, s.mat.rview, nullptr);
    nd_dr::DestroyImage(device, s.mat.img);
    nd_dr::DestroyImage(device, s.o.s806);
    if (s.o.pipeline) dfn.vkDestroyPipeline(dev, s.o.pipeline, nullptr);
    if (s.o.layout) dfn.vkDestroyPipelineLayout(dev, s.o.layout, nullptr);
    if (s.o.sampler) dfn.vkDestroySampler(dev, s.o.sampler, nullptr);
    if (s.o.pool) dfn.vkDestroyDescriptorPool(dev, s.o.pool, nullptr);
    if (s.o.set_layout) dfn.vkDestroyDescriptorSetLayout(dev, s.o.set_layout, nullptr);
    N2State::X6& x = s.x6;
    if (x.pipeline) dfn.vkDestroyPipeline(dev, x.pipeline, nullptr);
    if (x.layout) dfn.vkDestroyPipelineLayout(dev, x.layout, nullptr);
    if (x.pool) dfn.vkDestroyDescriptorPool(dev, x.pool, nullptr);
    if (x.set_layout) dfn.vkDestroyDescriptorSetLayout(dev, x.set_layout, nullptr);
    if (x.r8view) dfn.vkDestroyImageView(dev, x.r8view, nullptr);
    nd_dr::DestroyImage(device, x.rgba);
    nd_dr::DestroyImage(device, x.r8);
    nd_dr::DestroyImage(device, x.out);
  }
  if (s.o.result.buffer) DestroyNativeUploadBuffer(s.o.result);
  if (s.x6.buf.buffer) DestroyNativeUploadBuffer(s.x6.buf);
  n2_.reset();
  n2_bits_ = 0;
  n2_mat_frame_ = n2_mat_walk_ = n2_mat_audit_ = n2_clr_feed_ = n2_clr_frame_ = n2_alias_hook_ = false;
  g_nd_r3_n2_loads = 0;
}
