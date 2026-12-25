// R2 "L-a: lights without marks". Part of quest/deferred, included by graphics_system.cpp after
// nd_validate.inc (member definitions of Gta4NativeGraphicsSystem inside rex::graphics::gta4_native).
//
// WHAT IT DOES. For the families whose bit is set in gta4_quest_nd_marks, the recorder does not record a
// local light's stencil mark (LightPassRole::kLocalStencilSetup, vs1, two-sided, ALWAYS, zfail
// DECR/INCR_WRAP, depth GEQUAL) and draws the paired contribution (kLocalContribution: NOTEQUAL 0xFF,
// pass REPLACE, depth LESS) with a pipeline whose stencil test is off (a copy of its fixed state with
// stencil_enable 0, nd_la_fixed; the key then drops every stencil field). Optionally
// (gta4_quest_nd_light_earlyout) the contribution's pixel shader is the early-out variant
// (quest/deferred/nd_spirv_earlyout.h): kill / -0 where the attenuation or the cone gives a zero RGB.
// Shaders, order, constants, the ONE/ONE/ADD fp16 blend are unchanged.
//
// EXACTNESS: RGB of the HDR is bit-exact at VRS 0 when (C1) the light's mesh covers every pixel with a
// non-zero contribution, (C2) blending +-0 is an identity (m2:
// -0 always, +0 except on a -0 dst; kill always; nd_earlyout_tests.cpp checks all 65 536
// dst in all six models), (C3) mark and contribution rasterise the same pixels (the stencil
// returns to its initial value after each light, so the stencil after the block is the
// same in both paths). The HDR ALPHA is NOT exact (lights write a >= 0.5 / {0,1} alpha
// wherever rasterised): gate R2 (quest/tools/nd/hdra_readers.py) decides whether c813.a reaches the
// picture. At VRS 4 a coarse fragment on a depth edge can paint a pixel the stencil used to reject:
// periphery only, reported, not bit-exact. The early-out alone is exact at any VRS.
//
// DEPTH CLAMP. The lean producer clamps the mark (two-sided z-fail volume policy,
// native_stencil_volume_policy.h); the contribution clips (title state, 0). A mismatched pair is dropped
// only when the clamped draw cannot reach below the depth range (the far plane under reverse Z: a
// clamped mark fragment there fails GEQUAL and counts, the clipped contribution never restores it, the
// reference keeps a 0x00 / 0xFE residue that ps0 (EQUAL 1 mask 1) and water (REPLACE wmask F0) read
// later). The bound is computed per light from the mark's VS registers (NdLaClipOfVs1). Crossing above
// the range (near plane) is exact under
// (i) scene depth <= the near-plane depth (window maximum 1, checked) and (ii) clip / clamp
// rasterise the in-range part alike; gta4_quest_nd_marks bit 30 keeps those marks too. A kept
// mark that may leave a residue (unpaired, other stencil pattern, clip class unknown / regs /
// low / high when kept) latches its depth-stencil surface: later marks on it are kept (their
// reference stencil test reads the residue).
//
// Admitted families (kNdLaAdmitted): ps6 and ps14 (R1 acceptance: ps14 ready, ps6 conditional). ps4 /
// ps5 / ps9 keep their marks unless bit 31 of the cvar is set (oracle runs only). Shadow pairs (vs2 /
// vs5 / vs6), contributions without a mark, reflections and every diagnostic frame keep today's path.
//
// HOOKS (graphics_system.cpp; all one bool test while the cvars are 0):
//   * NdLaLatch / NdLaEndFrame next to NdLatch / NdEndFrame (frame latch, logs);
//   * RecordNativeFrame, before "experiment: split long scopes": the mark hook NdLaDropMark (continue =
//     the mark is not recorded);
//   * GetOrCreateDrawPipeline: nd_la_contrib_ == &command -> NdLaContributionPipeline;
//   * the semantic lineage test skips a contribution drawn without the stencil test;
//   * nd_after_draw: NdLaAfterDraw resets nd_la_contrib_;
//   * GetOrCreatePipeline: key.nd_light_variant (nd_variant_override_) selects the
//     early-out module (NdLaEarlyOutModule); variant keys are not stored as recipes;
//   * shader registration: NdLaRegisterShader keeps the final SPIR-V of the five family
//     shaders (modules are patched and created lazily, the first time a variant is
//     wanted); DestroyShaderResources: NdLaDestroyModules.
//
// Cvars (hot reload, default off):
//   gta4_quest_nd_marks                 family bit mask (1 << NdFamily: 0x02 ps4, 0x04 ps5,
//                                       0x08 ps6, 0x10 ps9, 0x20 ps14) whose marks are
//                                       dropped; bit 31: also non-admitted families;
//                                       bit 30: strict clip test
//   gta4_quest_nd_light_earlyout        0 off, 1 kill, 2 write -0, 3 -0 + the body's alpha; | 0x10 cone;
//                                       | 0x100 NEGATIVE CONTROL: biased threshold, E where the RGB
//                                       factor < 0.02 (NOT exact; O0 must trip)
//   gta4_quest_nd_light_earlyout_families  family mask of the early-out (default 0x3E)
//   gta4_quest_nd_la_oracle N           O0(c)/(d) every N-th latched frame (left eye)
//   gta4_quest_nd_la_oracle_flags       bit 0 dump (edge), bit 1 right eye (R2: unavailable),
//                                       bit 2 VRS class
//
// Logs (logcat GTA4ND), every 5 s while anything is on, once when it goes off:
//   nd-la frames=.. marks=<seen>/<dropped> contrib=<la>/<all> eo=<eo draws>/<eligible>
//     fam=ps4:<la>/<all>,ps5:..,ps6:..,ps9:..,ps14:.. reject=diag:..,pair:..,family:..,
//     state:..,clip:..,latch:..,target:..,pipeline:.. clip=<mismatched pairs>:slab:..,high:..,
//     low:..,unknown:..,regs:.. latch=<kept marks that latched a surface>
//     eo_reject=module:..,sampler:..,colorout:..
//     late_miss=.. cpu_us=<avg>/<max> pipelines=<lookups again at the draw (target differs from
//     the prediction)>/<variant builds>
//   nd-la state kind=<mark|light> fam=.. st=<en>,<func>,<ref>,<cmask>,<wmask>,<pass>,
//     <fail>,<zfail>,<2s>,<ccw func>,<ccw pass>,<ccw zfail> depth=<en>/<func>/<write>
//     cull=<c> clamp=<0/1> clamp_pair=<mark>/<light> bias=.. ucp=.. blend=<packed RT0>
//     at=<a2c/alpha test> verdict=<ok|reason> clip=<equal|ok|low|high|regs|unknown:..>
//     (once per new combination)
//   nd-la clip verdict=<slab|high-ok|low|high|regs|unknown:..> fam=.. clamp=<m>/<f> type=<c208.x>
//     s=.. k=.. radius=.. w_centre=.. g_min=<min z - m w>/<slack> h_min=<min (1-m) w - z>/<slack>
//     viewport_z=<min>/<max>  (4 per class per session)
//   nd-la eo-module hash=.. fam=.. variant=<mode|cone<<2|biased<<3> index=<0..7> status=..
//     words=<added> slice=..  (once per module)

REXCVAR_DEFINE_UINT32(gta4_quest_nd_marks, 0, "GTA IV/Graphics/Native Renderer",
                      "R2 L-a: family bit mask (1 << NdFamily: 0x02 ps4, 0x04 ps5, 0x08 ps6, "
                      "0x10 ps9, 0x20 ps14) whose local-light stencil marks are not recorded; the "
                      "contribution is drawn without the stencil test. Only ps6 / ps14 are admitted "
                      "unless bit 31 is set (oracle runs). 0 = today's path")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_light_earlyout, 0, "GTA IV/Graphics/Native Renderer",
                      "R2: local-light contribution early-out where attenuation (or, with "
                      "bit 0x10, the cone) makes the RGB zero: 1 kill, 2 write -0, 3 write -0 + alpha. 0 = off. "
                      "| 0x100: O0 negative control (biased threshold, NOT exact)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_light_earlyout_families, 0x3E, "GTA IV/Graphics/Native Renderer",
                      "R2: family bit mask of the early-out (1 << NdFamily; default 0x3E = "
                      "ps4, ps5, ps6, ps9, ps14). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_la_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R2 O0(c)/(d): every N-th recorded frame the visible light block is the "
                      "reference (marks, no early-out) and the block is recorded again with L-a into "
                      "scratch images, compared bit for bit (logcat GTA4ND nd-la oracle). Needs "
                      "gta4_quest_nd_marks or _light_earlyout. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_la_oracle_flags, 0, "GTA IV/Graphics/Native Renderer",
                      "R2 O0: bit 0 dump the next sample (edge 0 -> 1; <user folder>/nd_la_oracle), "
                      "bit 1 right eye (needs R2 NdTwinView: logged as unavailable), bit 2 VRS class")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// the vs1 clip bound (pure, std only; included inside this namespace as quest/nfg/nfg_cvars.inc includes
// quest/n5/n5_plan.h, which includes it again - #pragma once)
#include "nd_la_clip.h"

namespace {

constexpr uint32_t kNdLaAdmitted = (1u << ::quest_nd::kNdFamPs6) | (1u << ::quest_nd::kNdFamPs14);
constexpr uint32_t kNdLaForceAll = 0x80000000u;
constexpr uint32_t kNdLaFamilyMask = 0x3Eu;  // ps4, ps5, ps6, ps9, ps14
constexpr uint64_t kNdLaSalt = 0x4C61A2D5E3F70011ull;
constexpr uint64_t kNdLaLogPeriodNs = 5'000'000'000ull;
// (kNdRecLa, the NdDrawCapture::flags bit of a contribution drawn without its mark, is
// defined in nd_capture.inc, which is included first.)

// Xenos compare functions and stencil ops (as NativeFixedFunctionState carries them).
enum : uint32_t {
  kNdCmpLess = 1, kNdCmpNotEqual = 5, kNdCmpGequal = 6, kNdCmpAlways = 7,
  kNdStKeep = 0, kNdStReplace = 2, kNdStIncrWrap = 6, kNdStDecrWrap = 7,
};

// gta4_quest_nd_marks bit 30: strict clip test: a mark whose clamped draw may cross the
// high depth side (the near plane) is kept as well (default: dropped, exact under
// assumptions (i) / (ii) of the earlier version, measured by O0(d)).
constexpr uint32_t kNdLaStrictClip = 0x40000000u;

// Where the mesh of a vs1 light volume can lie in clip space (host doubles from the mark's VS registers): NdLaClip /
// NdLaClipOfVs1 / kNdLaClipMargin live in quest/deferred/nd_la_clip.h (moved there for the host test, with the point
// path's k a parameter; L-a here keeps the default, kNdLaPointKLegacy = 2 - the earlier bound).
using quest_ndla::kNdLaClipMargin;
using quest_ndla::NdLaClip;
using quest_ndla::NdLaClipOfVs1;

bool NdLaHasEarlyFragmentTests(const std::vector<uint32_t>& words) {
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16;
    if (!count) return false;
    if ((words[i] & 0xFFFFu) == 16 && count >= 3 && words[i + 2] == 9) return true;  // EarlyFragmentTests
    i += count;
  }
  return false;
}

// The final SPIR-V of the five family shaders (registration thread) and the early-out
// modules made from it (recorder thread, lazily). One per process; guarded by `mutex`.
struct NdLaShaderStore {
  struct Entry {
    uint64_t hash = 0;
    std::array<std::vector<uint32_t>, 4> spirv;   // stock early / late, override early / late
    std::array<bool, 4> eft{};                    // the module declares EarlyFragmentTests
    // [variant slot (mode 1/2/3 x cone 0/1 x biased 0/1)][module index 0..7] (index as
    // GetOrCreatePipeline: (early_fragment_tests ? 4 : 0) + pixel_module_variant).
    std::array<std::array<VkShaderModule, 8>, 12> modules{};
    std::array<std::array<uint8_t, 8>, 12> tried{};
  };
  std::mutex mutex;
  std::unordered_map<const void*, Entry> entries;
};
NdLaShaderStore& NdLaStore() {
  static NdLaShaderStore store;
  return store;
}
// variant = mode (1 / 2 / 3) | cone << 2 | biased << 3 (kNdLaVariantBiased: the O0 negative
// control of gta4_quest_nd_light_earlyout bit 0x100). Values 1-3, 5-7, 9-11, 13-15: below every
// other key.nd_light_variant (0x60, 0x68.. N5 / N1, >= 0x80 R4 / fog / D5).
constexpr uint8_t kNdLaVariantBiased = 0x08u;
constexpr uint32_t kNdLaEarlyOutBiasedBit = 0x100u;
static_assert((0x0Fu | kNdLaVariantBiased) < 0x60u, "nd-la early-out variants collide with K1 / N5 / N1");
uint32_t NdLaVariantSlot(uint8_t variant) {
  return uint32_t(((variant & 3u) + 2u) % 3u) * 2u + ((variant >> 2) & 1u) +
         ((variant & kNdLaVariantBiased) ? 6u : 0u);
}

}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdLaState {
  // Latched cvars.
  uint32_t marks = 0, earlyout = 0, eo_families = 0;
  uint8_t variant = 0;  // mode | cone << 2 | biased << 3 (0 = no early-out this frame)
  // The pair the mark hook admitted (valid until NdLaAfterDraw / the next hook).
  NativeFixedFunctionState fixed{};    // the contribution's state with stencil_enable 0
  uint8_t family = 0;
  bool eo = false;                     // the early-out variant is wanted for this contribution
  bool eo_used = false;                // ... and NdLaPipeline returned it
  // Predicted contribution target / draw parameters and the pipeline for them.
  NativeRenderingTarget predicted{};
  uint32_t primitive_type = 0, user_pointer_stride = 0;
  bool primitive_restart = false;
  // Early-out variant cache: (base pipeline, variant) -> pipeline; reset on a new lookup
  // lifetime epoch.
  struct VariantEntry {
    VkPipeline base = VK_NULL_HANDLE;
    uint8_t variant = 0;
    VkPipeline pipeline = VK_NULL_HANDLE;
  };
  std::vector<VariantEntry> variants;
  uint64_t variants_epoch = 0;
  // Per-frame sampler verdict cache: key -> ok.
  struct SamplerEntry {
    uint64_t key = 0;
    bool ok = false;
  };
  std::array<SamplerEntry, 32> sampler_cache{};
  uint32_t sampler_cache_size = 0;
  bool broken = false;                 // a no-stencil pipeline failed: stop admitting
  // depth-stencil surfaces on which a kept mark may leave a stencil residue this frame
  // (unpaired, unknown stencil pattern, or clamp mismatch not proven harmless). Later marks on
  // such a surface are kept too: their reference stencil test would read the residue.
  std::array<const void*, 4> residue{};
  uint32_t residue_count = 0;
  bool residue_overflow = false;       // more than 4 surfaces: every surface counts
  std::array<uint32_t, 6> clip_logged{};  // clip detail lines per class (session)
  // Logs.
  std::unordered_set<uint64_t> state_logged;
  struct Window {
    uint64_t frames = 0, marks_seen = 0, marks_dropped = 0, contrib_all = 0, contrib_la = 0;
    uint64_t eo_draws = 0, eo_eligible = 0;
    std::array<uint64_t, 8> fam_la{}, fam_all{};
    uint64_t r_diag = 0, r_pair = 0, r_family = 0, r_state = 0, r_target = 0, r_pipeline = 0;
    // r_clip = drop refused by the clip test (clamp mismatch on a mark that may cross the depth
    // range), r_latch = refused because a residue is possible on this surface. clip_* count the
    // clamp-mismatched pairs by class (slab = inside the depth range: clamp is a no-op; high =
    // crosses only the high (near) side; low = may cross the low (far) side; unknown = no bound
    // (not vs1, registers unreadable / not finite); regs = mark and contribution geometry
    // registers differ). latch = kept marks that set the residue latch.
    uint64_t r_clip = 0, r_latch = 0;
    uint64_t clip_pairs = 0, clip_slab = 0, clip_high = 0, clip_low = 0, clip_unknown = 0,
             clip_regs = 0, latch = 0;
    // eo_module: no variant module / pipeline (patch refused, or a kill in a contribution that
    // keeps its stencil writes without early tests); eo_colorout: reserved (mode 2 is not
    // gated on the colour-output clamp: HDR RGB is never clamped).
    uint64_t eo_module = 0, eo_sampler = 0, eo_colorout = 0;
    uint64_t late_miss = 0, not_recorded = 0;
    uint64_t cpu_ns = 0, cpu_max_ns = 0, frame_ns = 0;
    uint64_t base_builds = 0, variant_builds = 0;
  } w;
  uint64_t last_log_ns = 0;
  bool active = false;  // anything on at the last latch
  uint64_t latch_count = 0;  // latches while on (oracle readback guard)
  // --- O0(c)/(d) oracle: the light block recorded a second time, L-a, into
  // eye-size scratch twins H' / D' of the HDR / depth-stencil, then compared bit for bit ---
  struct Oracle {
    // Scratch images (eye size; vkCreateImage through the stereo layer: they get twins).
    VkImage hdr = VK_NULL_HANDLE, ds = VK_NULL_HANDLE;
    VkDeviceMemory hdr_memory = VK_NULL_HANDLE, ds_memory = VK_NULL_HANDLE;
    VkImageView hdr_view = VK_NULL_HANDLE, ds_view = VK_NULL_HANDLE;
    VkFormat hdr_format = VK_FORMAT_UNDEFINED, ds_format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    VkImageLayout hdr_layout = VK_IMAGE_LAYOUT_UNDEFINED, ds_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool failed = false;           // image creation failed: no more samples
    NativeUploadBuffer buffer{};   // readback: H, H', S, S', Z, Z'
    bool coherent = true;
    uint64_t off[6] = {}, bytes[6] = {};
    // This frame.
    enum class Phase : uint8_t { kIdle, kArmed, kInBlock, kDone } phase = Phase::kIdle;
    NativeSurfaceImage* real_hdr = nullptr;
    NativeSurfaceImage* real_ds = nullptr;
    NativeRenderingTarget block{};
    size_t first = 0;              // S1 command index
    std::vector<std::pair<size_t, NativeRenderingTarget>> draws;  // block draws seen by the hook
    uint32_t scope_bits = 0;       // quest_stereo::NdScopeInfo at S1 (VRS level bits 8..15)
    // Pending readback.
    bool pending = false;
    uint32_t pending_slot = 0, pending_frame = 0;
    uint64_t pending_latch = 0;    // NdLaState::latch_count at V: read back only after a later latch
    uint32_t lights_la = 0, lights_all = 0, marks_dropped = 0, eo_draws = 0, replayed = 0;
    uint64_t counter = 0, samples = 0;
    uint32_t dump_edge = 0;
    std::string skip_reason;
  } oracle;
};

// ---------------------------------------------------------------- frame --
// RecordNativeFrame, right after NdLatch.
void Gta4NativeGraphicsSystem::NdLaLatch() {
  nd_la_frame_ = nd_eo_frame_ = nd_la_nostencil_ = nd_la_oracle_frame_ = false;
  nd_la_contrib_ = nullptr;
  nd_la_pipeline_ = VK_NULL_HANDLE;
  nd_variant_override_ = 0;
  const uint32_t marks = REXCVAR_GET(gta4_quest_nd_marks);
  const uint32_t earlyout = REXCVAR_GET(gta4_quest_nd_light_earlyout);
  const uint32_t eo_families = REXCVAR_GET(gta4_quest_nd_light_earlyout_families);
  const uint32_t oracle = REXCVAR_GET(gta4_quest_nd_la_oracle);
  const bool on = marks != 0 || ((earlyout & 3u) && eo_families);
  if (!on) {
    if (nd_la_ && nd_la_->active) {
      nd_la_->active = false;
      NdLaLog(true);
    }
    return;
  }
  if (!nd_la_) {
    nd_la_ = std::make_shared<NdLaState>();
    nd_la_->last_log_ns = NdNowNs();
    nd_la_->variants.reserve(16);
  }
  NdLaState& s = *nd_la_;
  ++s.latch_count;
  s.oracle.phase = NdLaState::Oracle::Phase::kIdle;
  if (!s.active) {
    s.active = true;
    NdLog(fmt::format("nd-la on marks={:#x} earlyout={:#x} families={:#x}", marks, earlyout,
                      eo_families));
  }
  s.marks = marks;
  s.earlyout = earlyout;
  s.eo_families = eo_families & kNdLaFamilyMask;
  const uint32_t mode = earlyout & 3u;
  s.variant = mode != 0 && s.eo_families
                  ? uint8_t(mode | ((earlyout & 0x10u) ? 4u : 0u) |
                            ((earlyout & kNdLaEarlyOutBiasedBit) ? kNdLaVariantBiased : 0u))
                  : uint8_t(0);
  s.sampler_cache_size = 0;
  s.residue_count = 0;
  s.residue_overflow = false;
  const uint64_t epoch = native_pipeline_lookup_lifetime_.epoch();
  if (epoch != s.variants_epoch) {
    s.variants.clear();
    s.variants_epoch = epoch;
  }
  nd_la_frame_ = marks != 0 && !s.broken;
  nd_eo_frame_ = s.variant != 0;
  ++s.w.frames;
  // O0(c)/(d): every N-th latched frame (not while a readback is pending, not on an R1 O-V
  // frame, not in a diagnostic frame) the visible path is the reference (marks, no
  // early-out) and the block is recorded again, L-a, into H' / D'.
  NdLaState::Oracle& o = s.oracle;
  if (o.pending && s.latch_count - o.pending_latch > 8) {  // the slot never completed
    o.pending = false;
    NdLog(fmt::format("nd-la oracle-skip f={} reason=lost", o.pending_frame));
  }
  if (oracle && !o.failed && !o.pending && !nd_ov_frame_ && ++o.counter % oracle == 0) {
    nd_la_oracle_frame_ = true;
    nd_la_frame_ = nd_eo_frame_ = false;
    o.phase = NdLaState::Oracle::Phase::kArmed;
    o.draws.clear();
    o.real_hdr = o.real_ds = nullptr;
    o.skip_reason.clear();
  }
}

// RecordNativeFrame exit (scope exit next to NdEndFrame).
void Gta4NativeGraphicsSystem::NdLaEndFrame() {
  if (!nd_la_ || !nd_la_->active) return;
  NdLaState& s = *nd_la_;
  if (nd_la_contrib_) ++s.w.late_miss;  // the admitted contribution never reached its draw
  if (nd_la_oracle_frame_ && s.oracle.phase != NdLaState::Oracle::Phase::kDone &&
      s.oracle.phase != NdLaState::Oracle::Phase::kIdle)
    NdLog(fmt::format("nd-la oracle-skip f={} reason={}", s.oracle.counter,
                      s.oracle.phase == NdLaState::Oracle::Phase::kArmed ? "no-block" : "open-block"));
  nd_la_oracle_frame_ = false;
  nd_la_contrib_ = nullptr;
  nd_la_pipeline_ = VK_NULL_HANDLE;
  nd_la_nostencil_ = false;
  s.w.cpu_ns += s.w.frame_ns;
  s.w.cpu_max_ns = std::max(s.w.cpu_max_ns, s.w.frame_ns);
  s.w.frame_ns = 0;
  if (NdNowNs() - s.last_log_ns >= kNdLaLogPeriodNs) NdLaLog(false);
}

void Gta4NativeGraphicsSystem::NdLaLog(bool final_flush) {
  if (!nd_la_) return;
  NdLaState& s = *nd_la_;
  s.last_log_ns = NdNowNs();
  NdLaState::Window& w = s.w;
  if (!w.frames && !final_flush) return;
  const auto fam = [&](uint32_t f) { return fmt::format("{}/{}", w.fam_la[f], w.fam_all[f]); };
  NdLog(fmt::format(
      "nd-la frames={} marks={}/{} contrib={}/{} eo={}/{} fam=ps4:{},ps5:{},ps6:{},ps9:{},ps14:{} "
      "reject=diag:{},pair:{},family:{},state:{},clip:{},latch:{},target:{},pipeline:{} "
      "clip={}:slab:{},high:{},low:{},unknown:{},regs:{} latch={} "
      "eo_reject=module:{},sampler:{},colorout:{} late_miss={} not_recorded={} "
      "cpu_us={:.1f}/{:.1f} pipelines={}/{} marks_cvar={:#x} earlyout={:#x}{}{}",
      w.frames, w.marks_seen, w.marks_dropped, w.contrib_la, w.contrib_all, w.eo_draws,
      w.eo_eligible, fam(::quest_nd::kNdFamPs4), fam(::quest_nd::kNdFamPs5),
      fam(::quest_nd::kNdFamPs6), fam(::quest_nd::kNdFamPs9), fam(::quest_nd::kNdFamPs14), w.r_diag,
      w.r_pair, w.r_family, w.r_state, w.r_clip, w.r_latch, w.r_target, w.r_pipeline, w.clip_pairs,
      w.clip_slab, w.clip_high, w.clip_low, w.clip_unknown, w.clip_regs, w.latch, w.eo_module,
      w.eo_sampler,
      w.eo_colorout, w.late_miss, w.not_recorded,
      w.frames ? double(w.cpu_ns) / double(w.frames) / 1000.0 : 0.0, double(w.cpu_max_ns) / 1000.0,
      w.base_builds, w.variant_builds, s.marks, s.earlyout, s.broken ? " broken=1" : "",
      final_flush ? " final=1" : ""));
  w = {};
}

// ---------------------------------------------------------------- marks --

// RecordNativeFrame, a mark (IsLocalStencilSetup) about to be recorded, after the
// light-pass reuse borrowed the open HDR scope. true: do not record it.
bool Gta4NativeGraphicsSystem::NdLaDropMark(const NativeCommand& mark, size_t command_index,
                                            const NativeRenderingTarget& target, bool in_scope,
                                            bool diag) {
  NdLaState& s = *nd_la_;
  const uint64_t start = NdNowNs();
  struct Timer {
    NdLaState& s;
    uint64_t start;
    ~Timer() { s.w.frame_ns += NdNowNs() - start; }
  } timer{s, start};
  if (nd_la_contrib_) ++s.w.late_miss;  // the previous pair's contribution was never drawn
  nd_la_contrib_ = nullptr;
  nd_la_nostencil_ = false;
  nd_la_pipeline_ = VK_NULL_HANDLE;
  ++s.w.marks_seen;
  const NativeFixedFunctionState& m = mark.fixed_function_state;
  // The residue latch. Every mark is classified before any reject below (a mark that is
  // kept for any reason, diagnostics included, may still leave a stencil residue): `clean`
  // = its contribution is known to restore every stencil pixel it changes.
  const auto residue_latched = [&]() {
    if (s.residue_overflow) return true;
    for (uint32_t i = 0; i < s.residue_count; ++i)
      if (s.residue[i] == static_cast<const void*>(target.depth_surface)) return true;
    return false;
  };
  const auto set_residue = [&]() {
    const bool mark_writes = m.stencil_enable && ((m.stencil_write_mask & 0xFFu) ||
                                                  (m.two_sided_stencil && (m.back_stencil_write_mask & 0xFFu)));
    if (!mark_writes || residue_latched()) return;
    ++s.w.latch;
    if (s.residue_count < s.residue.size()) s.residue[s.residue_count++] = target.depth_surface;
    else s.residue_overflow = true;
  };
  // --- the pair: the next draw after phase markers (at most 4 commands on) ---
  const NativeCommand* c = nullptr;
  size_t ci = 0;
  for (size_t i = command_index + 1; i < current_frame_.size() && i <= command_index + 4; ++i) {
    const NativeCommand& next = View(i);
    if (next.type == CommandType::kRenderPhaseMarker) continue;
    if ((next.type == CommandType::kDrawIndexedPrimitive || next.type == CommandType::kDrawPrimitive) &&
        IsSameLocalLightOccurrence(mark.lighting, next.lighting) &&
        next.lighting.stencil_setup_expected != 0 && next.pipeline_state) {
      c = &next;
      ci = i;
    }
    break;
  }
  // exactly one contribution per mark. A second contribution of the same occurrence
  // (none seen in the census: marks == lights) would test the stencil the dropped
  // mark no longer sets and lose its light.
  if (c) {
    for (size_t i = ci + 1; i < current_frame_.size() && i <= ci + 4; ++i) {
      const NativeCommand& next = View(i);
      if (next.type == CommandType::kRenderPhaseMarker) continue;
      if (next.lighting.role == LightPassRole::kLocalContribution && c->lighting.occurrence_id &&
          next.lighting.occurrence_id == c->lighting.occurrence_id)
        c = nullptr;
      break;
    }
  }
  if (!c) {
    set_residue();  // nothing known restores this mark's stencil
    ++s.w.r_pair;
    return false;
  }
  ++s.w.contrib_all;
  const NativeShader* ps = c->pipeline_state->pixel_shader_resource;
  const NativeShader* vs = c->pipeline_state->vertex_shader_resource;
  const NativeShader* mark_vs = mark.pipeline_state ? mark.pipeline_state->vertex_shader_resource : nullptr;
  const uint32_t family = ps ? uint32_t(::quest_nd::NdFamilyOfPs(ps->hash)) : 0u;
  const bool light_family = family >= ::quest_nd::kNdFamPs4 && family <= ::quest_nd::kNdFamPs14;
  if (light_family) ++s.w.fam_all[family];
  const bool vs_ok = vs && mark_vs && vs->hash == ::quest_nd::kNdVs3Hash &&
                     mark_vs->hash == ::quest_nd::kNdVs1Hash;
  // --- fixed state, checked to the bit. `stencil_verdict`: the mark / contribution
  // stencil pattern and geometry state of C3 / 3.8 (a failure there may leave a
  // residue); the blend / alpha checks only gate the L-a pipeline ---
  const NativeFixedFunctionState& f = c->fixed_function_state;
  const NativeBlendControlState blend = DecodeNativeBlendControl(f.blend_controls[0]);
  const char* stencil_verdict = nullptr;
  if (!m.stencil_enable || !m.two_sided_stencil) stencil_verdict = "mark-stencil";
  else if (m.stencil_function != kNdCmpAlways || m.ccw_stencil_function != kNdCmpAlways) stencil_verdict = "mark-func";
  else if (m.stencil_pass != kNdStKeep || m.stencil_fail != kNdStKeep || m.ccw_stencil_pass != kNdStKeep ||
           m.ccw_stencil_fail != kNdStKeep) stencil_verdict = "mark-ops";
  else if ((m.stencil_depth_fail != kNdStIncrWrap && m.stencil_depth_fail != kNdStDecrWrap) ||
           (m.ccw_stencil_depth_fail != kNdStIncrWrap && m.ccw_stencil_depth_fail != kNdStDecrWrap))
    stencil_verdict = "mark-zfail";
  else if (!m.depth_enable || m.depth_function != kNdCmpGequal || m.depth_write_enable) stencil_verdict = "mark-depth";
  else if (m.cull_mode != 0 && m.cull_mode != 4) stencil_verdict = "mark-cull";  // z-fail counts both faces
  else if (target.color_write_mask != 0) stencil_verdict = "mark-colour";
  else if (!f.stencil_enable || f.two_sided_stencil || f.stencil_function != kNdCmpNotEqual ||
           (f.stencil_reference & 0xFFu) != 0xFFu || (f.stencil_mask & 0xFFu) != 0xFFu ||
           (f.stencil_write_mask & 0xFFu) != 0xFFu) stencil_verdict = "light-stencil";
  else if (f.stencil_pass != kNdStReplace || f.stencil_fail != kNdStKeep || f.stencil_depth_fail != kNdStKeep)
    stencil_verdict = "light-ops";
  else if (!f.depth_enable || f.depth_function != kNdCmpLess || f.depth_write_enable) stencil_verdict = "light-depth";
  // The same clip space (D3D 0..w), viewport, no user clip plane (it would open the z-fail
  // volume). Depth bias: the same host bias on both draws (identical triangles,
  // C3: identical displaced depths, the complementary GEQUAL / LESS argument holds), and
  // none under a clamp mismatch (the clamp applies after the bias, the clip test below
  // reasons about undisplaced depths). A bias that is not representable is not applied
  // (depth_bias_enable stays 0), so the flags describe what the host draws.
  else if (m.negative_one_to_one_clip_space || f.negative_one_to_one_clip_space) stencil_verdict = "clip-space";
  else if (m.user_clip_plane_enable_mask || f.user_clip_plane_enable_mask) stencil_verdict = "user-clip";
  else if (m.viewport_bits != f.viewport_bits) stencil_verdict = "viewport";
  else if (m.depth_bias_enable != f.depth_bias_enable ||
           (m.depth_bias_enable &&
            (m.depth_bias_bits != f.depth_bias_bits ||
             m.slope_scaled_depth_bias_bits != f.slope_scaled_depth_bias_bits ||
             m.depth_clamp_enable != f.depth_clamp_enable)))
    stencil_verdict = "depth-bias";
  const char* verdict = stencil_verdict;
  if (!verdict) {
    if (!(blend.source_color == 1u && blend.destination_color == 1u && blend.color_operation == 0u &&
          blend.source_alpha == 1u && blend.destination_alpha == 1u && blend.alpha_operation == 0u))
      verdict = "light-blend";
    else if (f.alpha_test_enable || f.alpha_to_mask_enable)
      verdict = "light-alpha";
  }
  // --- Depth clamp. The lean producer clamps every two-sided z-fail mark
  // (native_stencil_volume_policy.h, lean_builder.inc), the contribution keeps the title's
  // clip (0). The pair is exact as today when the clamp pair is equal; with a mismatch only
  // when the clamped draw has no fragment outside the depth range on the low (far) side,
  // where a clamped mark fragment fails GEQUAL and counts while the clipped contribution
  // never restores it (a residue in the reference that L-a cannot reproduce). The high
  // (near) side is harmless under (i) / (ii) of unless the strict bit is set.
  const char* clip_verdict = nullptr;
  NdLaClip clip{};
  if (!stencil_verdict && m.depth_clamp_enable != f.depth_clamp_enable) {
    ++s.w.clip_pairs;
    // VS registers [first, first + count) of a draw as the GPU will read them (host floats):
    // the worker-ring copy BindCommonDrawState binds (same test), else the guest bank it
    // materializes. false: not available.
    const auto vs_registers = [&](const NativeCommand& d, uint32_t first, uint32_t count, float* out) {
      const NativeShader* shader = d.pipeline_state ? d.pipeline_state->vertex_shader_resource : nullptr;
      const size_t begin = size_t(first) * 16, end = size_t(first + count) * 16;
      if (!shader || end > kVertexConstantsSize) return false;
      if (REXCVAR_GET(gta4_native_partial_constant_upload) &&
          end > NativeConstantUploadPrefix(shader, kVertexConstantsSize))
        return false;
      if (d.worker_vertex_constants_offset && d.worker_pixel_constants_offset &&
          d.worker_ring_serial == recording_ring_serial_ &&
          worker_ring_valid_.load(std::memory_order_acquire) && worker_constant_ring_.buffer &&
          worker_constant_ring_.mapping) {
        std::memcpy(out, worker_constant_ring_.mapping + d.worker_vertex_constants_offset + begin,
                    end - begin);
        return true;
      }
      if (!d.shader_state || !d.shader_state->vertex_constants) return false;
      const auto& version = d.shader_state->vertex_constants;
      const std::vector<uint8_t>* bank = AuthoritativeConstantState::MaterializeView(version);
      if (!bank || bank->size() < end || (version->materialized_bytes && version->materialized_bytes < end))
        return false;
      for (size_t w = 0; w < size_t(count) * 4; ++w) {
        uint32_t word;
        std::memcpy(&word, bank->data() + begin + w * 4, sizeof(word));
        out[w] = std::bit_cast<float>(__builtin_bswap32(word));
      }
      return true;
    };
    float m8[16], m208[32], c8[16], c208[36];
    const bool mark_vs1 = mark_vs && mark_vs->hash == ::quest_nd::kNdVs1Hash;
    const bool contrib_vs3 = vs && vs->hash == ::quest_nd::kNdVs3Hash;
    if (!mark_vs1 || !contrib_vs3) {
      clip_verdict = "unknown:vs";
    } else if (!vs_registers(mark, 8, 4, m8) || !vs_registers(mark, 208, 8, m208)) {
      clip_verdict = "unknown:bank";
    } else {
      clip = NdLaClipOfVs1(m8, m208);
      // The geometry registers the vs1 paths read (c8..c11, c208, c209, c212, c213; the cone
      // types 2 / 4 also c210, c211, c214, c215) must be the contribution's, bit for bit:
      // the bound is the clamped draw's whichever of the two it is (vs3 builds the same mesh
      // from the same registers, C3).
      // vs3 reads one more register than vs1 from c213 on (decoded stock modules: the parallel
      // paths read vs1 c213 / c214 / c215 where vs3 reads c214 / c215 / c216; c208 .. c212 are the
      // same): mark register r >= 213 pairs with contribution register r + 1.
      bool regs_equal = vs_registers(*c, 8, 4, c8) && vs_registers(*c, 208, 9, c208) &&
                        std::memcmp(m8, c8, sizeof(m8)) == 0;
      const bool cone = clip.type == 2.0f || clip.type == 4.0f;
      for (uint32_t r : {208u, 209u, 212u, 213u, 210u, 211u, 214u, 215u}) {
        if (!regs_equal) break;
        if (!cone && (r == 210u || r == 211u || r == 214u || r == 215u)) continue;
        const uint32_t cr = r >= 213u ? r + 1u : r;
        regs_equal = std::memcmp(&m208[(r - 208) * 4], &c208[(cr - 208) * 4], 16) == 0;
      }
      if (!regs_equal) {
        // Diagnostic: which geometry register differs between mark and contribution.
        static int regs_diag_logged = 0;
        if (regs_diag_logged < 12) {
          ++regs_diag_logged;
          std::string d;
          for (uint32_t r = 8; r < 12; ++r)
            if (std::memcmp(&m8[(r - 8) * 4], &c8[(r - 8) * 4], 16) != 0)
              d += fmt::format(" c{}: m=({:.6g},{:.6g},{:.6g},{:.6g}) c=({:.6g},{:.6g},{:.6g},{:.6g})", r,
                               m8[(r - 8) * 4], m8[(r - 8) * 4 + 1], m8[(r - 8) * 4 + 2], m8[(r - 8) * 4 + 3],
                               c8[(r - 8) * 4], c8[(r - 8) * 4 + 1], c8[(r - 8) * 4 + 2], c8[(r - 8) * 4 + 3]);
          for (uint32_t r = 208; r < 216; ++r) {
            const uint32_t cr = r >= 213u ? r + 1u : r;  // vs3 shift (see above)
            if (std::memcmp(&m208[(r - 208) * 4], &c208[(cr - 208) * 4], 16) != 0)
              d += fmt::format(" m.c{}/c.c{}: m=({:.6g},{:.6g},{:.6g},{:.6g}) c=({:.6g},{:.6g},{:.6g},{:.6g})", r, cr,
                               m208[(r - 208) * 4], m208[(r - 208) * 4 + 1], m208[(r - 208) * 4 + 2],
                               m208[(r - 208) * 4 + 3], c208[(cr - 208) * 4], c208[(cr - 208) * 4 + 1],
                               c208[(cr - 208) * 4 + 2], c208[(cr - 208) * 4 + 3]);
          }
          NdLog(fmt::format("nd-la regs-diff fam={} cmd={}{}", ::quest_nd::NdFamilyName(uint8_t(family)),
                            command_index, d));
        }
      }
      // The low side: window depths below the one z_ndc = 0 maps to (viewport min <= max:
      // z_ndc < 0, the far plane under reverse Z).
      const float min_depth = std::bit_cast<float>(m.viewport_bits[4]);
      const float max_depth = std::bit_cast<float>(m.viewport_bits[5]);
      const bool low_is_g = !(max_depth < min_depth);
      const bool low_safe = low_is_g ? clip.low_safe : clip.high_safe;
      const bool high_safe = low_is_g ? clip.high_safe : clip.low_safe;
      const bool strict = (s.marks & kNdLaStrictClip) != 0;
      // (i) of the earlier version is Z(p) <= the window maximum the clamped side gets: the
      // depth buffer holds [0, 1], so only a window reaching 1 proves it (a window ending
      // below 1 makes a clamped high fragment fail GEQUAL on nearer scene points and
      // count).
      const float window_max = std::clamp(std::max(min_depth, max_depth), 0.0f, 1.0f);
      const bool high_harmless = window_max >= 1.0f;
      if (!clip.ok) clip_verdict = "unknown:regs";
      else if (!regs_equal) clip_verdict = "regs";
      else if (!low_safe) clip_verdict = "low";
      else if (!high_safe && (strict || !high_harmless)) clip_verdict = "high";
      if (clip.ok && regs_equal && low_safe) ++(high_safe ? s.w.clip_slab : s.w.clip_high);
    }
    if (clip_verdict) {
      if (clip_verdict[0] == 'u') ++s.w.clip_unknown;
      else if (clip_verdict[0] == 'r') ++s.w.clip_regs;
      else if (clip_verdict[0] == 'l') ++s.w.clip_low;
    }
    // Detail lines (session): 4 per class, with the numbers of the bound.
    const uint32_t cls = !clip_verdict ? (clip.high_safe && clip.low_safe ? 0u : 1u)
                         : clip_verdict[0] == 'l'                         ? 2u
                         : clip_verdict[0] == 'h'                         ? 3u
                         : clip_verdict[0] == 'r'                         ? 4u
                                                                          : 5u;
    if (s.clip_logged[cls] < 4) {
      ++s.clip_logged[cls];
      NdLog(fmt::format(
          "nd-la clip verdict={} fam={} clamp={}/{} type={} s={:.4g} k={:.3g} radius={:.4g} "
          "w_centre={:.6g} g_min={:.4g}/{:.3g} h_min={:.4g}/{:.3g} viewport_z={}/{} cmd={}",
          clip_verdict ? clip_verdict : (cls == 0 ? "slab" : "high-ok"),
          ::quest_nd::NdFamilyName(uint8_t(family)), m.depth_clamp_enable, f.depth_clamp_enable,
          clip.type, clip.s, clip.k, clip.radius, clip.w_centre, clip.g_min, clip.g_slack,
          clip.h_min, clip.h_slack, std::bit_cast<float>(m.viewport_bits[4]),
          std::bit_cast<float>(m.viewport_bits[5]), command_index));
    }
  }
  // A kept mark is clean when its pair restores what it changes: the stencil pattern holds
  // and the clamp pair is equal or proven harmless (an unknown / low crossing may leave a
  // residue: later marks on this depth-stencil surface keep their marks).
  if (stencil_verdict || clip_verdict) set_residue();
  {
    // One line per new combination (closes the census gap: ccw zfail).
    const uint64_t key = NdMix(NdMix(NdMix(NdMix(0x1A, family), m.stencil_depth_fail),
                                     m.ccw_stencil_depth_fail | uint64_t(m.cull_mode) << 8 |
                                         uint64_t(m.depth_clamp_enable) << 16 |
                                         uint64_t(f.depth_clamp_enable) << 17),
                               uint64_t(f.stencil_function) | uint64_t(f.stencil_pass) << 8 |
                                   uint64_t(f.depth_function) << 16 | uint64_t(f.cull_mode) << 24 |
                                   uint64_t(f.blend_controls[0]) << 32) ^
                         (verdict ? NdMix(0x2B, uint64_t(uintptr_t(verdict))) : 0);
    if (s.state_logged.size() < 64 && s.state_logged.insert(key).second) {
      const auto line = [&](const char* kind, const NativeFixedFunctionState& x) {
        NdLog(fmt::format(
            "nd-la state kind={} fam={} st={},{},{:#x},{:#x},{:#x},{},{},{},{},{},{},{} depth={}/{}/{} "
            "cull={} clamp={} clamp_pair={}/{} bias={} ucp={:#x} blend={:#x} at={}/{} verdict={} "
            "clip={}",
            kind, ::quest_nd::NdFamilyName(uint8_t(family)), x.stencil_enable, x.stencil_function,
            x.stencil_reference, x.stencil_mask, x.stencil_write_mask, x.stencil_pass, x.stencil_fail,
            x.stencil_depth_fail, x.two_sided_stencil, x.ccw_stencil_function, x.ccw_stencil_pass,
            x.ccw_stencil_depth_fail, x.depth_enable, x.depth_function, x.depth_write_enable,
            x.cull_mode, x.depth_clamp_enable, m.depth_clamp_enable, f.depth_clamp_enable,
            uint32_t(x.depth_bias_enable), x.user_clip_plane_enable_mask, x.blend_controls[0],
            x.alpha_to_mask_enable, x.alpha_test_enable, verdict ? verdict : "ok",
            m.depth_clamp_enable == f.depth_clamp_enable ? "equal"
            : clip_verdict                               ? clip_verdict
                                                         : "ok"));
      };
      line("mark", m);
      line("light", f);
    }
  }
  if (diag) {
    ++s.w.r_diag;
    return false;
  }
  // --- family and VS kinds (vs1 mark -> vs3 contribution only) ---
  const uint32_t bit = light_family ? (1u << family) : 0u;
  bool drop_wanted = nd_la_frame_ && light_family && (s.marks & bit) &&
                     ((kNdLaAdmitted & bit) || (s.marks & kNdLaForceAll));
  const bool eo_wanted = nd_eo_frame_ && light_family && (s.eo_families & bit);
  if (!vs_ok || (!drop_wanted && !eo_wanted)) {
    ++s.w.r_family;
    return false;
  }
  if (verdict) {
    ++s.w.r_state;
    return false;
  }
  // The drop needs a harmless clamp pair and no possible residue on this surface (the
  // early-out alone keeps the mark: the stencil is today's, exact either way).
  if (drop_wanted && clip_verdict) {
    ++s.w.r_clip;
    drop_wanted = false;
  } else if (drop_wanted && residue_latched()) {
    ++s.w.r_latch;
    drop_wanted = false;
  }
  if (!drop_wanted && !eo_wanted) return false;
  // --- target: the mark already borrowed the open eye-size HDR scope ---
  const NativeSurfaceImage* hdr = target.color_surfaces[0];
  if (!in_scope || !hdr || hdr->format != VK_FORMAT_R16G16B16A16_SFLOAT || target.width < 512 ||
      target.height < 512 || target.is_reflection || !target.depth_surface ||
      !(target.depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT)) {
    ++s.w.r_target;
    return false;
  }
  // The contribution's own target (no allocation: its surfaces exist, it is in this scope).
  NativeRenderingTarget ctarget{};
  if (!ResolveRenderingTarget(*c, VK_NULL_HANDLE, 0, 0, ctarget, false) ||
      !NativeRenderingAttachmentsEqual(ctarget, target) || !ctarget.color_write_mask ||
      ctarget.temporal_shader) {
    ++s.w.r_target;
    return false;
  }
  // Primitive / restart of the draw (as TryPrewarmDrawPipeline reads them; UP draws are
  // not light volumes and were excluded above).
  uint32_t primitive_type = 0, stride = 0;
  bool restart = false;
  if (c->type == CommandType::kDrawPrimitive && c->bytes.size() >= sizeof(DrawPrimitiveCommand)) {
    DrawPrimitiveCommand draw{};
    std::memcpy(&draw, c->bytes.data(), sizeof(draw));
    primitive_type = draw.primitive_type;
  } else if (c->type == CommandType::kDrawIndexedPrimitive && c->index_buffer &&
             c->bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand draw{};
    std::memcpy(&draw, c->bytes.data(), sizeof(draw));
    primitive_type = draw.primitive_type;
    const bool index32 = (c->index_buffer->flags & kIndex32Flag) != 0;
    const VkPrimitiveTopology topology = ConvertPrimitiveTopology(draw.primitive_type);
    const bool strip = topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ||
                       topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
                       topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    restart = draw.primitive_restart_enabled && strip &&
              (index32 || draw.primitive_restart_index <= UINT16_MAX);
  } else {
    ++s.w.r_target;
    return false;
  }
  // --- the early-out for this contribution (single-mip images, equal filters) ---
  bool eo = eo_wanted && NdLaSamplersOk(*c, uint8_t(family));
  if (eo_wanted && !eo) ++s.w.eo_sampler;
  const bool drop = drop_wanted;
  if (!drop && !eo) return false;
  // --- the pipeline (built now, synchronously the first time) ---
  s.fixed = c->fixed_function_state;
  if (drop) s.fixed.stencil_enable = 0;
  s.family = uint8_t(family);
  s.eo = eo;
  s.predicted = ctarget;
  s.primitive_type = primitive_type;
  s.user_pointer_stride = stride;
  s.primitive_restart = restart;
  nd_la_nostencil_ = drop;
  VkPipeline pipeline = NdLaPipeline(*c, primitive_type, ctarget, stride, restart);
  if (!pipeline) {
    ++s.w.r_pipeline;
    if (drop) {
      s.broken = true;  // never seen: a no-stencil copy of a working state failed to build
      nd_la_frame_ = false;
      NdLog(fmt::format("nd-la pipeline failed fam={} ps={:016X}: marks kept from now on",
                        ::quest_nd::NdFamilyName(uint8_t(family)), ps ? ps->hash : 0));
    }
    nd_la_nostencil_ = false;
    return false;
  }
  nd_la_contrib_ = c;
  nd_la_pipeline_ = pipeline;
  if (!drop) return false;  // early-out only: the mark is recorded as today
  ++s.w.marks_dropped;
  if (nd_light_frame_) NdLightMarkDropped(mark, command_index);
  return true;
}

// Every G-buffer stage the family samples with an implicit LOD has one mip level and min
// == mag filter without anisotropy (the LOD of a quad whose neighbours were killed is
// undefined; with these samplers the result does not depend on it). ps14's stage 0 (the
// cookie) is sampled with an explicit LOD.
bool Gta4NativeGraphicsSystem::NdLaSamplersOk(const NativeCommand& c, uint8_t family) {
  NdLaState& s = *nd_la_;
  uint32_t mask = c.used_texture_mask & 0xFFFFu;
  if (family == ::quest_nd::kNdFamPs14) mask &= ~1u;
  for (; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    const auto& texture = c.textures[stage];
    if (!texture) return false;
    const xenos::xe_gpu_texture_fetch_t& fetch = c.texture_fetches[stage];
    uint32_t fetch_words[6] = {};
    std::memcpy(fetch_words, &fetch, std::min(sizeof(fetch_words), sizeof(fetch)));
    uint64_t key = NdMix(0x5A, texture->generation);
    for (uint32_t word : fetch_words) key = NdMix(key, word);
    bool found = false, ok = false;
    for (uint32_t i = 0; i < s.sampler_cache_size; ++i) {
      if (s.sampler_cache[i].key == key) {
        found = true;
        ok = s.sampler_cache[i].ok;
        break;
      }
    }
    if (!found) {
      const auto entry = native_texture_images_.find(texture->generation);
      const NativeTextureImage* image =
          entry != native_texture_images_.end() ? entry->second.get() : nullptr;
      NativeSamplerKey effective{};
      const NativeSampler* sampler = image ? GetOrCreateSampler(fetch, image, &effective) : nullptr;
      ok = image && image->mip_levels == 1 && sampler && sampler->sampler &&
           effective.min_filter == effective.mag_filter &&
           effective.aniso_filter == xenos::AnisoFilter::kDisabled;
      if (s.sampler_cache_size < s.sampler_cache.size())
        s.sampler_cache[s.sampler_cache_size++] = {key, ok};
    }
    if (!ok) return false;
  }
  return true;
}

// The contribution's pipeline: no stencil test (nd_la_nostencil_) and / or the early-out
// variant (s.eo). Base: GetOrCreateDrawPipelineCore with the modified fixed state under a
// salted memo signature (another slot of the same memo; the T5 (b) table and the lean P4b
// path are not used: identity 0, empty key). Variant: GetOrCreatePipeline with
// nd_variant_override_ (key.nd_light_variant), cached per (base, variant).
VkPipeline Gta4NativeGraphicsSystem::NdLaPipeline(const NativeCommand& c, uint32_t primitive_type,
                                                  const NativeRenderingTarget& target,
                                                  uint32_t user_pointer_stride,
                                                  bool primitive_restart_enable) {
  NdLaState& s = *nd_la_;
  QuestDrawPipelineView view;
  view.state = c.pipeline_state.get();
  view.fixed = nd_la_nostencil_ ? &s.fixed : &c.fixed_function_state;
  view.memo_signature = nd_la_nostencil_ ? (NdMix(c.pipeline_memo_signature, kNdLaSalt) | 1u)
                                         : c.pipeline_memo_signature;
  view.quest_identity = 0;
  view.hint_state = nullptr;
  view.type = c.type;
  const VkPipeline base = GetOrCreateDrawPipelineCore(view, primitive_type, target,
                                                      user_pointer_stride, primitive_restart_enable,
                                                      false);
  s.eo_used = false;
  if (!base || !s.eo || !s.variant) return base;
  for (const NdLaState::VariantEntry& e : s.variants) {
    if (e.base == base && e.variant == s.variant) {
      s.eo_used = e.pipeline != VK_NULL_HANDLE;
      return e.pipeline ? e.pipeline : base;
    }
  }
  // First use of this (base, variant): build it (once per session per combination).
  if (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    primitive_type = uint32_t(xenos::PrimitiveType::kTriangleList);
    primitive_restart_enable = false;
  }
  nd_variant_override_ = s.variant;
  const VkPipeline variant = GetOrCreatePipeline(*view.state, *view.fixed, primitive_type, target,
                                                 user_pointer_stride, primitive_restart_enable,
                                                 false);
  nd_variant_override_ = 0;
  ++s.w.variant_builds;
  if (!variant) ++s.w.eo_module;
  if (s.variants.size() < 64) s.variants.push_back({base, s.variant, variant});
  s.eo_used = variant != VK_NULL_HANDLE;
  return variant ? variant : base;  // without the early-out: also exact
}

// GetOrCreateDrawPipeline of the admitted contribution (nd_la_contrib_ == &command).
VkPipeline Gta4NativeGraphicsSystem::NdLaContributionPipeline(
    const NativeCommand& command, uint32_t primitive_type, const NativeRenderingTarget& target,
    uint32_t user_pointer_stride, bool primitive_restart_enable) {
  NdLaState& s = *nd_la_;
  const uint64_t start = NdNowNs();
  VkPipeline pipeline = nd_la_pipeline_;
  if (!pipeline || primitive_type != s.primitive_type || user_pointer_stride != s.user_pointer_stride ||
      primitive_restart_enable != s.primitive_restart ||
      !NativeRenderingAttachmentsEqual(target, s.predicted) ||
      target.color_write_mask != s.predicted.color_write_mask ||
      target.guest_samples != s.predicted.guest_samples ||
      target.temporal_shader != s.predicted.temporal_shader) {
    // The draw's real target differs from the prediction: the same lookup for it.
    pipeline = NdLaPipeline(command, primitive_type, target, user_pointer_stride,
                            primitive_restart_enable);
    nd_la_pipeline_ = pipeline;
    ++s.w.base_builds;
    if (!pipeline) ++s.w.r_pipeline;  // the draw is rejected (no light this frame)
  }
  s.w.frame_ns += NdNowNs() - start;
  return pipeline;
}

// nd_after_draw of the admitted contribution (after NdObserveDraws: the R1 capture has
// read nd_la_contrib_ / nd_la_nostencil_ for kNdRecLa).
void Gta4NativeGraphicsSystem::NdLaAfterDraw(const NativeCommand& command, bool recorded) {
  NdLaState& s = *nd_la_;
  (void)command;
  if (recorded) {
    if (nd_la_nostencil_) {
      ++s.w.contrib_la;
      ++s.w.fam_la[s.family & 7u];
    }
    if (s.eo_used) ++s.w.eo_draws;
    if (s.eo) ++s.w.eo_eligible;
  } else {
    ++s.w.not_recorded;
  }
  nd_la_contrib_ = nullptr;
  nd_la_pipeline_ = VK_NULL_HANDLE;
  nd_la_nostencil_ = false;
}

// ---------------------------------------------------------------- shaders --
// Shader registration (pixel shaders), after the colourless modules: keeps the final
// SPIR-V of the five family shaders. No module is created here.
void Gta4NativeGraphicsSystem::NdLaRegisterShader(const NativeShader* shader, uint64_t hash,
                                                  const std::vector<uint32_t>& stock_early,
                                                  const std::vector<uint32_t>& stock_late,
                                                  const std::vector<uint32_t>& override_early,
                                                  const std::vector<uint32_t>& override_late) {
  const ::quest_nd::NdFamily family = ::quest_nd::NdFamilyOfPs(hash);
  if (!shader || family < ::quest_nd::kNdFamPs4 || family > ::quest_nd::kNdFamPs14) return;
  NdLaShaderStore& store = NdLaStore();
  std::lock_guard lock(store.mutex);
  NdLaShaderStore::Entry& e = store.entries[shader];
  if (e.hash == hash && !e.spirv[0].empty()) return;
  e = {};
  e.hash = hash;
  e.spirv = {stock_early, stock_late, override_early, override_late};
  for (uint32_t i = 0; i < 4; ++i) e.eft[i] = NdLaHasEarlyFragmentTests(e.spirv[i]);
}

// GetOrCreatePipeline (key.nd_light_variant): the early-out module of `shader` for
// `variant` (mode | cone << 2 | biased << 3) and module index (EFT ? 4 : 0) + pixel module variant.
// Patched and created the first time; VK_NULL_HANDLE when not possible (logged once).
VkShaderModule Gta4NativeGraphicsSystem::NdLaEarlyOutModule(const NativeShader* shader,
                                                            uint8_t variant, uint32_t index,
                                                            bool stencil_writes) {
  if (!shader || index >= 8 || !(variant & 3u)) return VK_NULL_HANDLE;
  NdLaShaderStore& store = NdLaStore();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash) return VK_NULL_HANDLE;
  NdLaShaderStore::Entry& e = it->second;
  const uint32_t slot = NdLaVariantSlot(variant);
  const uint32_t source = index & 3u;
  // A contribution that keeps its stencil writes (REPLACE) may only be KILLED after
  // EarlyFragmentTests: the stencil write then happens before the shader runs. Modes 2 / 3
  // (write -0 / -0 + alpha) never discard, so their stencil writes happen either way.
  if ((variant & 3u) == 1u && stencil_writes && !(index >= 4 || e.eft[source]))
    return VK_NULL_HANDLE;
  if (e.tried[slot][index]) return e.modules[slot][index];
  e.tried[slot][index] = 1;
  const char* status = "patched";
  const char* why = "";
  uint32_t added = 0, slice = 0;
  std::vector<uint32_t> words = e.spirv[source];
  if (words.empty()) {
    status = "unsupported";
    why = "no-spirv";
  } else {
    const ::quest_nd::NdEarlyOutSpec spec =
        ::quest_nd::NdEarlyOutSpecFor(e.hash, uint8_t(variant & 3u), (variant & 4u) != 0,
                                      (variant & kNdLaVariantBiased) != 0);
    ::quest_nd::NdEarlyOutInfo info;
    const ::quest_nd::NdEarlyOutStatus result = ::quest_nd::NdPatchLightEarlyOut(words, spec, &info);
    added = info.added_words;
    slice = info.slice;
    if (result != ::quest_nd::NdEarlyOutStatus::kPatched) {
      status = ::quest_nd::NdEarlyOutStatusName(result);
      why = info.why;
      words.clear();
    } else if (index >= 4 && !e.eft[source]) {
      auto early = AddSpirvEarlyFragmentTests(words);
      if (early) words = std::move(*early);
      else {
        status = "unsupported";
        why = "early-tests";
        words.clear();
      }
    }
  }
  if (!words.empty()) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device)
      e.modules[slot][index] = ui::vulkan::util::CreateShaderModule(
          vulkan_device, words.data(), words.size() * sizeof(uint32_t));
    if (!e.modules[slot][index]) {
      status = "unsupported";
      why = "vkCreateShaderModule";
    }
  }
  NdLog(fmt::format("nd-la eo-module hash={:016X} fam={} variant={} index={} status={}{}{} words={} slice={}",
                    e.hash, ::quest_nd::NdFamilyName(uint8_t(::quest_nd::NdFamilyOfPs(e.hash))),
                    variant, index, status, *why ? ":" : "", why, added, slice));
  return e.modules[slot][index];
}

// DestroyShaderResources: the early-out modules (pipelines made from them stay valid).
void Gta4NativeGraphicsSystem::NdLaDestroyModules() {
  NdLaShaderStore& store = NdLaStore();
  std::lock_guard lock(store.mutex);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (auto& [shader, e] : store.entries) {
    (void)shader;
    for (auto& modules : e.modules) {
      for (VkShaderModule& module : modules) {
        if (module && vulkan_device)
          vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
        module = VK_NULL_HANDLE;
      }
    }
  }
  store.entries.clear();
  if (nd_la_) {
    nd_la_->variants.clear();
    nd_la_->variants_epoch = 0;
  }
}

// ---------------------------------------------------------------- O0(c)/(d) oracle --
// left eye. On an oracle frame (NdLaLatch) the visible path is the reference: S1 before the
//   first mark / contribution of the eye-size HDR block (the scope is open:
//       its content is defined), the caller ends the scope: copy HDR -> H' and the
//       depth-stencil (both aspects) -> D' (image -> image: the stereo tape repeats the copy
//       on the right eye's twins);
//   V   at the first command outside the block (another target, or any non-draw command
//       other than a phase marker), the caller ends the scope: a scope of its own on
//       {H', D'} (LOAD / STORE, full eye area; the stereo layer adds the eye foveation as for
//       any eye-size scope) replays every draw of [S1, V) in title order with the L-a
//       transform (NdLaDropMark with the cvars' families: marks dropped, contributions
//       through NdLaPipeline with the early-out per cvar; anything else as is), through the
//       same RecordIndexedPrimitive / RecordPrimitive with the target's views swapped for
//       H' / D'. The R0 / R1 / R7 hooks are suspended for the replay. Then H, H', the
//       stencil and depth of D and D' are copied to a readback buffer;
//   readback after the slot fence (NdLaOracleOnSlotCompleted): bit-exact comparison.
// The draws' resources (constant ring, descriptor pages, G-buffer) live until the end of the
// frame and nothing writes them between S1 and V (R1 D3 / D4). Merged indexed followers
// (never marks / contributions) are replayed one by one with their head's target.
// Log: nd-la oracle n=.. f=.. eye=L px=.. exact=.. rgb_diff=.. rgb_max=r/g/b sign0=..
//   a_diff=.. a_max=.. st_diff=.. st_pairs=<ref>:<la>:<n>,.. depth_diff=.. lights=<la>/<all>
//   marks_dropped=.. eo=<variant> eo_draws=.. vrs=<level> vrs_class=<diff px with a 2x2 depth
//   edge, flag bit 2> replayed=.. first_rgb=x,y;..
//   nd-la oracle-skip f=.. reason=..
namespace {
constexpr uint64_t NdLaAlign(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }
uint32_t NdLaDepthBytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
      return 4;
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_D16_UNORM_S8_UINT:
      return 2;
    default:
      return 0;
  }
}
}  // namespace

// due: 0 nothing, 1 S1 (copy before this draw), 2 V (replay before this command).
// target: the draw's target (null for a non-draw command).
uint32_t Gta4NativeGraphicsSystem::NdLaOracleCheck(const NativeCommand& command,
                                                   const NativeRenderingTarget* target,
                                                   size_t command_index, bool in_scope, bool diag) {
  NdLaState::Oracle& o = nd_la_->oracle;
  using Phase = NdLaState::Oracle::Phase;
  const auto skip = [&](const char* reason) {
    o.phase = Phase::kDone;
    o.draws.clear();
    NdLog(fmt::format("nd-la oracle-skip f={} reason={}", o.counter, reason));
    return 0u;
  };
  if (o.phase == Phase::kArmed) {
    if (!target) return 0;
    const bool light = IsLocalStencilSetup(command.lighting) ||
                       command.lighting.role == LightPassRole::kLocalContribution;
    if (!light) return 0;
    const NativeSurfaceImage* hdr = target->color_surfaces[0];
    if (!hdr || hdr->format != VK_FORMAT_R16G16B16A16_SFLOAT || target->width < 1024 ||
        target->is_reflection || !target->depth_surface || target->samples != VK_SAMPLE_COUNT_1_BIT ||
        !(target->depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT))
      return 0;  // not the eye block (reflection / small target): keep waiting
    if (diag) return skip("diag");
    if (!in_scope) return skip("s1-scope");  // the HDR scope is not open: its content is not settled
    if (target->color_attachment_mask != 1u) return skip("mrt");
    o.block = *target;
    o.real_hdr = target->color_surfaces[0];
    o.real_ds = target->depth_surface;
    o.first = command_index;
    o.draws.clear();
    o.draws.emplace_back(command_index, *target);
    o.phase = Phase::kInBlock;
    return 1;
  }
  if (o.phase != Phase::kInBlock) return 0;
  if (target && NativeRenderingAttachmentsEqual(*target, o.block) &&
      target->temporal_shader == o.block.temporal_shader) {
    if (command.type != CommandType::kDrawIndexedPrimitive && command.type != CommandType::kDrawPrimitive)
      return skip("up-draw-in-block");
    if (diag) return skip("diag");
    o.draws.emplace_back(command_index, *target);
    return 0;
  }
  // V: this command is outside the block.
  o.phase = Phase::kDone;
  return o.draws.empty() ? 0u : 2u;
}

// Scratch images and the readback buffer, matching the real HDR / depth-stencil.
bool Gta4NativeGraphicsSystem::NdLaOracleEnsure() {
  NdLaState::Oracle& o = nd_la_->oracle;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const uint32_t w = o.real_hdr->width, h = o.real_hdr->height;
  if (o.hdr && (o.width != w || o.height != h || o.hdr_format != o.real_hdr->format ||
                o.ds_format != o.real_ds->format)) {
    NdLaOracleDestroy();  // eye size / format changed (not in practice)
  }
  if (!o.hdr) {
    const auto make = [&](VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                          VkImage& image, VkDeviceMemory& memory, VkImageView& view) {
      VkImageCreateInfo ci{};
      ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
      ci.imageType = VK_IMAGE_TYPE_2D;
      ci.format = format;
      ci.extent = {w, h, 1};
      ci.mipLevels = 1;
      ci.arrayLayers = 1;
      ci.samples = VK_SAMPLE_COUNT_1_BIT;
      ci.tiling = VK_IMAGE_TILING_OPTIMAL;
      ci.usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      if (dfn.vkCreateImage(device, &ci, nullptr, &image) != VK_SUCCESS) return false;
      VkMemoryRequirements requirements;
      dfn.vkGetImageMemoryRequirements(device, image, &requirements);
      const uint32_t types = requirements.memoryTypeBits & vulkan_device->memory_types().device_local;
      if (!types) return false;
      VkMemoryAllocateInfo allocate{};
      allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
      allocate.allocationSize = requirements.size;
      allocate.memoryTypeIndex = uint32_t(std::countr_zero(types));
      if (dfn.vkAllocateMemory(device, &allocate, nullptr, &memory) != VK_SUCCESS) return false;
      if (dfn.vkBindImageMemory(device, image, memory, 0) != VK_SUCCESS) return false;
      VkImageViewCreateInfo vi{};
      vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      vi.image = image;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = format;
      vi.subresourceRange = {aspect, 0, 1, 0, 1};
      return dfn.vkCreateImageView(device, &vi, nullptr, &view) == VK_SUCCESS;
    };
    o.width = w;
    o.height = h;
    o.hdr_format = o.real_hdr->format;
    o.ds_format = o.real_ds->format;
    const VkImageAspectFlags ds_aspect =
        o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    if (!make(o.hdr_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, o.hdr,
              o.hdr_memory, o.hdr_view) ||
        !make(o.ds_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, ds_aspect, o.ds, o.ds_memory,
              o.ds_view)) {
      NdLaOracleDestroy();
      o.failed = true;
      NdLog("nd-la oracle: scratch image creation failed (oracle off)");
      return false;
    }
    o.hdr_layout = o.ds_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    NdLog(fmt::format("nd-la oracle: scratch images {}x{} hdr={} ds={}", w, h, uint32_t(o.hdr_format),
                      uint32_t(o.ds_format)));
  }
  const uint64_t px = uint64_t(w) * h;
  const uint32_t zb = NdLaDepthBytes(o.ds_format);
  if (!zb) return false;
  const uint64_t sizes[6] = {px * 8, px * 8, px, px, px * zb, px * zb};
  uint64_t total = 0;
  for (uint32_t i = 0; i < 6; ++i) {
    o.off[i] = total;
    o.bytes[i] = sizes[i];
    total = NdLaAlign(total + sizes[i], 256);
  }
  if (!o.buffer.buffer || o.buffer.capacity < total) {
    if (o.buffer.buffer) DestroyNativeUploadBuffer(o.buffer);
    o.buffer = NativeUploadBuffer{};
    if (!CreateNativeUploadBuffer(NdLaAlign(total, 1u << 20), o.buffer, true)) {
      o.buffer = NativeUploadBuffer{};
      return false;
    }
    o.coherent = (vulkan_device->memory_types().host_coherent & (1u << o.buffer.memory_type)) != 0;
    NdLog(fmt::format("nd-la oracle: readback buffer {} MB", o.buffer.capacity >> 20));
  }
  return true;
}

namespace {
// Layout transition of a whole image (one mip, one layer).
template <typename Functions>
void NdLaBarrier(const Functions& dfn, VkCommandBuffer command_buffer, VkImage image,
                 VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                 VkPipelineStageFlags src_stages, VkAccessFlags src_access,
                 VkPipelineStageFlags dst_stages, VkAccessFlags dst_access) {
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.srcAccessMask = src_access;
  barrier.dstAccessMask = dst_access;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {aspect, 0, 1, 0, 1};
  dfn.vkCmdPipelineBarrier(command_buffer, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1,
                           &barrier);
}
constexpr VkPipelineStageFlags kNdLaDepthStages =
    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
constexpr VkAccessFlags kNdLaDepthAccess =
    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
constexpr VkAccessFlags kNdLaColourAccess =
    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
}  // namespace

// S1 (the caller ended the scope): HDR -> H', depth-stencil -> D' (image -> image).
void Gta4NativeGraphicsSystem::NdLaOracleS1(VkCommandBuffer command_buffer) {
  NdLaState::Oracle& o = nd_la_->oracle;
  using Phase = NdLaState::Oracle::Phase;
  const auto skip = [&](const char* reason) {
    o.phase = Phase::kDone;
    o.draws.clear();
    NdLog(fmt::format("nd-la oracle-skip f={} reason={}", o.counter, reason));
  };
  if (!o.real_hdr || !o.real_ds || o.real_hdr->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      o.real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED || !NdLaOracleEnsure())
    return skip("objects");
#if REX_PLATFORM_ANDROID
  o.scope_bits = quest_stereo::NdScopeInfo(command_buffer);
  if (o.scope_bits & kNdScopeMultiview) return skip("multiview");
#endif
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags ds_aspect =
      o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  const NativeImageLayoutSynchronization hdr_sync =
      ImageLayoutSynchronization(o.real_hdr->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization ds_sync = ImageLayoutSynchronization(o.real_ds->layout, ds_aspect);
  NdLaBarrier(dfn, command_buffer, o.real_hdr->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              o.real_hdr->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hdr_sync.stages, hdr_sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.real_ds->resource.image, ds_aspect, o.real_ds->layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ds_sync.stages, ds_sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  // H' / D': whatever they held (the previous sample's readback copies read them, or a
  // failed replay left them as attachments: wait for every stage).
  NdLaBarrier(dfn, command_buffer, o.hdr, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  NdLaBarrier(dfn, command_buffer, o.ds, ds_aspect, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = copy.srcSubresource;
  copy.extent = {o.width, o.height, 1};
  dfn.vkCmdCopyImage(command_buffer, o.real_hdr->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     o.hdr, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  VkImageCopy ds_copies[2]{};
  uint32_t ds_count = 0;
  for (const VkImageAspectFlags aspect : {VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                          VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)}) {
    if (!(ds_aspect & aspect)) continue;
    VkImageCopy& c = ds_copies[ds_count++];
    c.srcSubresource = {aspect, 0, 0, 1};
    c.dstSubresource = c.srcSubresource;
    c.extent = {o.width, o.height, 1};
  }
  dfn.vkCmdCopyImage(command_buffer, o.real_ds->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     o.ds, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ds_count, ds_copies);
  NdLaBarrier(dfn, command_buffer, o.real_hdr->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.real_hdr->layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, hdr_sync.stages, hdr_sync.access);
  NdLaBarrier(dfn, command_buffer, o.real_ds->resource.image, ds_aspect,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.real_ds->layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, ds_sync.stages, ds_sync.access);
  // H' / D' wait as attachments for V.
  NdLaBarrier(dfn, command_buffer, o.hdr, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              kNdLaColourAccess);
  NdLaBarrier(dfn, command_buffer, o.ds, ds_aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT, kNdLaDepthStages, kNdLaDepthAccess);
  o.hdr_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  o.ds_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
}

// V (the caller ended the scope): the L-a replay into H' / D', then the readback copies.
void Gta4NativeGraphicsSystem::NdLaOracleV(VkCommandBuffer command_buffer) {
  NdLaState& s = *nd_la_;
  NdLaState::Oracle& o = s.oracle;
  if (o.draws.empty() || o.hdr_layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      !o.buffer.buffer || !o.real_hdr || !o.real_ds) {
    NdLog(fmt::format("nd-la oracle-skip f={} reason=no-s1", o.counter));
    o.draws.clear();
    return;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags ds_aspect =
      o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  // --- suspend the per-draw hooks; L-a on for the replay ---
  const bool saved_frame_active = nd_frame_active_, saved_light = nd_light_frame_,
             saved_census = nd_census_frame_, saved_stats = nd_stats_frame_;
  quest_ndp::NdpId saved_r7 = nd_r7_draw_;
  quest_ndp::NdpId saved_e9_skip = nd_e9_skip_;
  quest_ndp::NdpId saved_e9_head = nd_e9_head_;
  nd_frame_active_ = nd_light_frame_ = nd_census_frame_ = nd_stats_frame_ = false;
  nd_r7_draw_ = nd_e9_skip_ = nd_e9_head_ = nullptr;
  const NdLaState::Window saved_window = s.w;
  s.w = {};
  s.residue_count = 0;  // the replay starts at S1 on the pre-block stencil (latch)
  s.residue_overflow = false;
  nd_la_frame_ = s.marks != 0 && !s.broken;
  nd_eo_frame_ = s.variant != 0;
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  // --- the scope on H' / D' ---
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = o.hdr_view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth = colour;
  depth.imageView = o.ds_view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {o.width, o.height}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
  info.pDepthAttachment = (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
  info.pStencilAttachment = (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  uint32_t lights_all = 0, replayed = 0, failed = 0;
  size_t next = 0;  // index into o.draws
  const NativeRenderingTarget* head = nullptr;
  const size_t last = o.draws.back().first;
  for (size_t i = o.first; i <= last && i < current_frame_.size(); ++i) {
    const NativeCommand& cmd = Cmd(i);
    if (cmd.type != CommandType::kDrawIndexedPrimitive && cmd.type != CommandType::kDrawPrimitive) continue;
    if (next < o.draws.size() && o.draws[next].first == i) head = &o.draws[next++].second;
    if (!head) continue;
    NativeRenderingTarget t = *head;
    t.color_views[0] = o.hdr_view;
    t.depth_view = o.ds_view;
    if (IsLocalStencilSetup(cmd.lighting) && NdLaDropMark(cmd, i, *head, true, false)) continue;
    if (cmd.lighting.role == LightPassRole::kLocalContribution) ++lights_all;
    const bool recorded = cmd.type == CommandType::kDrawIndexedPrimitive
                              ? RecordIndexedPrimitive(command_buffer, cmd, t.width, t.height, t,
                                                       recording_resources_)
                              : RecordPrimitive(command_buffer, cmd, t.width, t.height, t,
                                                recording_resources_);
    ++replayed;
    if (!recorded) ++failed;
    if (nd_la_contrib_ == &cmd) NdLaAfterDraw(cmd, recorded);
  }
  dfn.vkCmdEndRendering(command_buffer);
  // --- restore ---
  nd_la_contrib_ = nullptr;
  nd_la_pipeline_ = VK_NULL_HANDLE;
  nd_la_nostencil_ = false;
  o.lights_la = uint32_t(s.w.contrib_la);
  o.lights_all = lights_all;
  o.marks_dropped = uint32_t(s.w.marks_dropped);
  o.eo_draws = uint32_t(s.w.eo_draws);
  o.replayed = replayed;
  s.w = saved_window;
  nd_la_frame_ = nd_eo_frame_ = false;
  nd_frame_active_ = saved_frame_active;
  nd_light_frame_ = saved_light;
  nd_census_frame_ = saved_census;
  nd_stats_frame_ = saved_stats;
  nd_r7_draw_ = saved_r7;
  nd_e9_skip_ = saved_e9_skip;
  nd_e9_head_ = saved_e9_head;
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  if (failed) {
    NdLog(fmt::format("nd-la oracle-skip f={} reason=replay-failed draws={}/{}", o.counter, failed,
                      replayed));
    o.draws.clear();
    return;  // H' / D' stay in attachment layouts; the next S1 transitions from UNDEFINED
  }
  // --- readback copies: H, H', S, S', Z, Z' ---
  const NativeImageLayoutSynchronization hdr_sync =
      ImageLayoutSynchronization(o.real_hdr->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization ds_sync = ImageLayoutSynchronization(o.real_ds->layout, ds_aspect);
  NdLaBarrier(dfn, command_buffer, o.real_hdr->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              o.real_hdr->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hdr_sync.stages, hdr_sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.real_ds->resource.image, ds_aspect, o.real_ds->layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ds_sync.stages, ds_sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.hdr, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              kNdLaColourAccess, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.ds, ds_aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kNdLaDepthStages, kNdLaDepthAccess,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  const auto to_buffer = [&](VkImage image, VkImageAspectFlags aspect, uint32_t region) {
    VkBufferImageCopy copy{};
    copy.bufferOffset = o.off[region];
    copy.imageSubresource = {aspect, 0, 0, 1};
    copy.imageExtent = {o.width, o.height, 1};
    dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               o.buffer.buffer, 1, &copy);
  };
  to_buffer(o.real_hdr->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 0);
  to_buffer(o.hdr, VK_IMAGE_ASPECT_COLOR_BIT, 1);
  if (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) {
    to_buffer(o.real_ds->resource.image, VK_IMAGE_ASPECT_STENCIL_BIT, 2);
    to_buffer(o.ds, VK_IMAGE_ASPECT_STENCIL_BIT, 3);
  }
  if (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) {
    to_buffer(o.real_ds->resource.image, VK_IMAGE_ASPECT_DEPTH_BIT, 4);
    to_buffer(o.ds, VK_IMAGE_ASPECT_DEPTH_BIT, 5);
  }
  NdLaBarrier(dfn, command_buffer, o.real_hdr->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.real_hdr->layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, hdr_sync.stages, hdr_sync.access);
  NdLaBarrier(dfn, command_buffer, o.real_ds->resource.image, ds_aspect,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.real_ds->layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, ds_sync.stages, ds_sync.access);
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                           1, &host, 0, nullptr, 0, nullptr);
  o.hdr_layout = o.ds_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  o.pending = true;
  o.pending_slot = active_frame_slot_ & 1u;
  o.pending_frame = uint32_t(o.counter);
  o.pending_latch = s.latch_count;
  o.draws.clear();
}

// After the slot fence: the comparison.
void Gta4NativeGraphicsSystem::NdLaOracleOnSlotCompleted(uint32_t slot) {
  if (!nd_la_) return;
  NdLaState& s = *nd_la_;
  NdLaState::Oracle& o = s.oracle;
  // (A completion of this slot before the next latch is the previous submission's.)
  if (!o.pending || slot != o.pending_slot || s.latch_count == o.pending_latch || !o.buffer.mapping)
    return;
  o.pending = false;
  if (!o.coherent) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.buffer.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  const uint8_t* base = o.buffer.mapping;
  const uint16_t* ref = reinterpret_cast<const uint16_t*>(base + o.off[0]);
  const uint16_t* la = reinterpret_cast<const uint16_t*>(base + o.off[1]);
  const uint8_t* st_ref = base + o.off[2];
  const uint8_t* st_la = base + o.off[3];
  const uint32_t zb = NdLaDepthBytes(o.ds_format);
  const uint8_t* z_ref = base + o.off[4];
  const uint8_t* z_la = base + o.off[5];
  const uint32_t w = o.width, h = o.height;
  const uint32_t flags = REXCVAR_GET(gta4_quest_nd_la_oracle_flags);
  uint64_t exact = 0, rgb_diff = 0, sign0 = 0, a_diff = 0, st_diff = 0, depth_diff = 0, vrs_class = 0;
  uint32_t rgb_max[3] = {}, a_max = 0;
  std::vector<uint64_t> st_pairs_count(65536, 0);
  std::string first_rgb;
  uint32_t first_count = 0;
  const auto depth_at = [&](uint32_t x, uint32_t y) {
    uint32_t v = 0;
    std::memcpy(&v, z_ref + (uint64_t(y) * w + x) * zb, zb);
    return v;
  };
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const uint64_t p = uint64_t(y) * w + x;
      const uint16_t* a = ref + p * 4;
      const uint16_t* b = la + p * 4;
      bool rgb = false, only_sign0 = true;
      for (uint32_t c = 0; c < 3; ++c) {
        if (a[c] == b[c]) continue;
        rgb = true;
        if (!((a[c] & 0x7FFFu) == 0 && (b[c] & 0x7FFFu) == 0)) only_sign0 = false;
        rgb_max[c] = std::max(rgb_max[c], ::quest_nd::ndUlp16(a[c], b[c]));
      }
      if (a[3] != b[3]) {
        ++a_diff;
        a_max = std::max(a_max, ::quest_nd::ndUlp16(a[3], b[3]));
      }
      if (rgb) {
        if (only_sign0) ++sign0;
        else ++rgb_diff;
        if (first_count < 16) {
          first_rgb += fmt::format("{}{},{}", first_count ? ";" : "", x, y);
          ++first_count;
        }
        // VRS class: the other pixel of its 2x2 coarse fragment column / row has another depth.
        if (zb && (flags & 4u)) {
          const uint32_t d = depth_at(x, y);
          const uint32_t xn = (x ^ 1u) < w ? (x ^ 1u) : x, yn = (y ^ 1u) < h ? (y ^ 1u) : y;
          if (depth_at(xn, y) != d || depth_at(x, yn) != d || depth_at(xn, yn) != d) ++vrs_class;
        }
      }
      if (st_ref[p] != st_la[p]) {
        ++st_diff;
        ++st_pairs_count[uint32_t(st_ref[p]) << 8 | st_la[p]];
      }
      if (zb && std::memcmp(z_ref + p * zb, z_la + p * zb, zb) != 0) ++depth_diff;
      if (!rgb && a[3] == b[3]) ++exact;
    }
  }
  std::string pairs;
  uint32_t shown = 0;
  for (uint32_t key = 0; key < st_pairs_count.size() && shown < 8; ++key) {
    if (!st_pairs_count[key]) continue;
    pairs += fmt::format("{}{:02X}:{:02X}:{}", shown++ ? "," : "", key >> 8, key & 0xFFu,
                         st_pairs_count[key]);
  }
  ++o.samples;
  const uint32_t vrs_level = (o.scope_bits >> 8) & 0xFFu;
  NdLog(fmt::format(
      "nd-la oracle n={} f={} eye=L px={} exact={} rgb_diff={} rgb_max={}/{}/{} sign0={} a_diff={} "
      "a_max={} st_diff={} st_pairs={} depth_diff={} lights={}/{} marks_dropped={} eo={} eo_draws={} "
      "vrs={} vrs_class={} replayed={} first_rgb={}{}",
      o.samples, o.pending_frame, uint64_t(w) * h, exact, rgb_diff, rgb_max[0], rgb_max[1], rgb_max[2],
      sign0, a_diff, a_max, st_diff, pairs.empty() ? "-" : pairs, depth_diff, o.lights_la, o.lights_all,
      o.marks_dropped, s.variant, o.eo_draws, vrs_level,
      (flags & 4u) ? std::to_string(vrs_class) : std::string("-"), o.replayed,
      first_rgb.empty() ? "-" : first_rgb, (flags & 2u) ? " right=unavailable(R2 NdTwinView)" : ""));
  // Dump on a 0 -> 1 edge of flag bit 0: raw H / H' (RGBA16F) and S / S' (R8), <w>x<h>.
  const uint32_t dump_bit = flags & 1u;
  if (dump_bit && !o.dump_edge) {
    std::error_code error;
    const auto directory = rex::filesystem::GetUserFolder() / "nd_la_oracle";
    std::filesystem::create_directories(directory, error);
    const auto write = [&](const char* name, const uint8_t* data, uint64_t bytes) {
      const auto path = directory / fmt::format("{}_{}_{}x{}.raw", o.samples, name, w, h);
      if (FILE* file = std::fopen(path.string().c_str(), "wb")) {
        std::fwrite(data, 1, size_t(bytes), file);
        std::fclose(file);
      }
    };
    write("hdr_ref_rgba16f", base + o.off[0], o.bytes[0]);
    write("hdr_la_rgba16f", base + o.off[1], o.bytes[1]);
    write("stencil_ref_r8", base + o.off[2], o.bytes[2]);
    write("stencil_la_r8", base + o.off[3], o.bytes[3]);
    NdLog(fmt::format("nd-la oracle-dump n={} dir={}", o.samples, directory.string()));
  }
  o.dump_edge = dump_bit;
}

// NdDestroyObjects (shutdown): scratch images and the readback buffer.
void Gta4NativeGraphicsSystem::NdLaOracleDestroy() {
  if (!nd_la_) return;
  NdLaState::Oracle& o = nd_la_->oracle;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (o.hdr_view) dfn.vkDestroyImageView(device, o.hdr_view, nullptr);
    if (o.ds_view) dfn.vkDestroyImageView(device, o.ds_view, nullptr);
    if (o.hdr) dfn.vkDestroyImage(device, o.hdr, nullptr);
    if (o.ds) dfn.vkDestroyImage(device, o.ds, nullptr);
    if (o.hdr_memory) dfn.vkFreeMemory(device, o.hdr_memory, nullptr);
    if (o.ds_memory) dfn.vkFreeMemory(device, o.ds_memory, nullptr);
  }
  o.hdr_view = o.ds_view = VK_NULL_HANDLE;
  o.hdr = o.ds = VK_NULL_HANDLE;
  o.hdr_memory = o.ds_memory = VK_NULL_HANDLE;
  o.hdr_layout = o.ds_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  o.width = o.height = 0;
}

// Shutdown: the readback buffer too.
void Gta4NativeGraphicsSystem::NdLaOracleRelease() {
  if (!nd_la_) return;
  NdLaOracleDestroy();
  if (nd_la_->oracle.buffer.buffer) DestroyNativeUploadBuffer(nd_la_->oracle.buffer);
  nd_la_->oracle.buffer = NativeUploadBuffer{};
  nd_la_->oracle.pending = false;
}
