// Instrumentation of the end-of-G-buffer -> composite chain and M1 (S1 reuses the H1 attachments, so H1
// + S1 + H2 are one pass) with its macro-oracle O-M1. Part of quest/deferred, included by
// graphics_system.cpp after nd_la.inc (member definitions of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native; nd_la.inc's NdLaBarrier / NdLaAlign / NdLaDepthBytes are reused).
//
// ---- M1 --------------------------------------------------------------
// NdR3S1 is the predicate "NdColorlessStencil" of the spec: a draw on an eye-size colorless
// depth-stencil target (color_attachment_mask 0, stencil aspect) that
//   (a) is no light pass (command.lighting.role == kNone: IsLocalStencilSetup, the R2 path
//       NdLaDropMark and the kLightSetup GPU range never see it, and the semantic light
//       lineage RecordSetup stays where it is: under IsLocalStencilSetup);
//   (b) has a vertex shader and no pixel shader;
//   (c) has no VS texture (used_texture_mask and override_used_texture_mask 0): with (b) the
//       draw samples no image at all, so no image it binds can be an attachment of the open
//       scope (the "post-swap VkImage" condition of the spec holds vacuously);
//   (d) writes no depth (depth_write_enable 0) and has the stencil test on.
// With gta4_quest_nd_loads & 4 such a draw enters the existing reuse gate of the light marks
// ("rendering && IsLocalStencilSetup(...) || M1"), whose other checks are unchanged (reuse cvar,
// no diagnostics, the depth content current, and ReuseNativeLightingAttachments: the same depth
// view / surface / format / samples / size, the open scope has colors, the draw none and a zero
// color write mask, neither presenter nor reflection). The draw then keeps the open scope's
// color bindings with its zero write mask: the pipeline gets the scope's color formats and
// colorWriteMask 0 (the mechanism of the marks), no color ownership is claimed.
//
// EXACTNESS (E1). Old: H1 scope (STORE) | S1 depth-only scope (LOAD/STORE) | H2 scope (LOAD).
// New: one scope, the same draws in the same order. (1) STORE -> LOAD of RGBA16F and D32S8 is
// lossless (UBWC lossless): every draw sees the same attachment bytes at its start. (2) No draw
// of the region samples c813 / d810 (S1 samples nothing by (b)(c); H1 / H2 draws are recorded
// exactly as before and a draw sampling its own attachment is a feedback loop in both paths).
// (3) Depth / stencil tests and blending run in API primitive order inside a pass whatever the
// bin grid, and per sample: S1's stencil result does not depend on whether a fragment shader
// (the empty one of gta4_native_empty_fragment) runs or on the shading rate (per-sample tests,
// no discard, no depth export, color writes masked). (4) S1 gets the same stereo treatment in the
// open scope as in its own: the gate (graphics_system.cpp, nd_r3_same) admits M1 only when
// quest_stereo::SameScopeTreatment(treatment of S1's own colorless scope, treatment of the open
// scope) holds (same kind eye / shared - a mixed scope is not replayed for the right eye, an eye
// depth-only S1 scope is -, same left window = render area / scissor clamp, same right replay
// area), the open scope is neither multiview nor dead-skipped (NdScopeInfo) and has exactly one
// colour (LiveColorAttachments < 2: never multiview, and the same FoveationFor status as a
// depth-only scope at every VRS level; the rate would not matter anyway: no PS, per-sample
// tests). The right eye replays the merged scope's tape with twin views: the same draws on the
// twin of d810. Hence every pixel / sample sees the same operation sequence: bit-exact, both
// eyes, any VRS. Nothing crosses frames.
// Old path (cvar off, R1 O-V frames, R2 O0 frames, diagnostic frames - the gate's own checks):
// the light marks' gate exactly as before.
//
// ---- O-M1 macro-oracle (the R2 O0 method of nd_la.inc, same frame) -----------------
// gta4_quest_nd_r3_oracle N: every N-th frame with M1 live (R2 L-a / early-out off on that frame:
// both paths draw the marks) the visible path is the NEW one (merged). At the first draw of the
// eye HDR block (c RGBA16F + depth-stencil, one color, width >= 1024) recorded inside the open
// scope, the scope is ended and HDR -> H', depth-stencil -> D' are copied (image -> image: the
// stereo tape repeats the copies on the right eye's twins). At V (the first command outside the
// block: another target or a non-draw command other than a phase marker) the region's draws are
// recorded again into {H', D'} the OLD way: each with the target it had before M1 (S1: its
// colorless target), a new scope whenever the attachment set changes (H1 tail | S1 | H2), merged
// indexed / UP runs as the visible path recorded them (indexed_merge_count_override_ /
// RecordPrimitiveUpBatch), the R0 / R1 / R7 per-draw hooks suspended (as NdLaOracleV). Then
// H, H', stencil and depth of D and D' are copied to a readback buffer for the left eye, the right
// eye (quest_stereo::RightEye of the four images) or both, and compared after the slot fence over
// the WHOLE image (inside and outside the eye window): RGBA16 bits (sign of zero, alpha), depth
// bits, stencil bytes. A region without an admitted S1 is skipped (nothing to compare).
//   gta4_quest_nd_r3_oracle_flags: bit 1 both eyes every sample (default: L and R alternate);
//   bit 2 left only.
// Log: nd-r3-oracle item=M1 n=.. f=.. eye=L|R px=.. full_diff=.. win_diff=.. out_diff=.. rgb_diff=..
//   sign0=.. a_diff=.. st_diff=.. depth_diff=.. bbox=x0,y0,x1,y1 first=x,y;.. merged=<S1> draws=..
//   replayed=<draws> scopes=<replayed scopes> vrs=<level> win=<x0,y0,x1,y1 of the eye>
//   hint=-|seed|window|fsr|m1 seed_idle=.. gap=.. sf=.. vf=.. win_chg=.. area_ne=.. fsr_ne=..
//   sfsr=.. sarea=.. rscopes=.. (provenance of the reference: NdR3OracleOnSlotCompleted)
//   nd-r3-oracle-skip f=.. reason=.. (seed-idle / replay-dead / cross-frame carry the provenance)
// (the first-run defect): H' / D' are eye images; unused for 120 frames (the oracle off between
// settings) they turn dead-skip idle, which skipped the seed copies and the replay scope. S therefore
// consumes both with a 1-texel readback before seeding them.
//
// ---- R3 dry-run (gta4_quest_nd_r3_dryrun; nothing recorded differently) ------------------
//   X3 M1: S1-like draws (colorless eye-size stencil target, not a light): predicate failures
//      by reason, gate failures (the light gate's fail codes 1..21; 22 = the M1 stereo guard:
//      not one colour, multiview / dead-skipped open scope or another stereo treatment),
//      would-merge (fail 0).
//   X3 C3: at the first G-buffer scope (>= 3 colors + depth, width >= 1024) every LOAD color slot
//      is looked up in the known-clear table (written by RecordResolveClears and the explicit
//      clear path): hit = the surface's current color writer is that clear (writer serial), same
//      VkImage (resolve-swap rotates images), same format, full rectangle. Frames where every LOAD
//      slot hits = C3 coverage (gate >= 95 %). The eye-window treatment is not compared (whole-eye
//      and window-change frames would miss in the real C3).
//   X2: why gta4_quest_clear_materialize did not replace a materialization (needs that cvar on):
//      no-owner, self, old-frame, kind-other, x-norec / x-noisy / x-serial / decode / geometry /
//      x-inexact (explicit-clear owners), and for kResolveClear owners (the C2 case) the verdict
//      C2 would give: r-ok / r-norec / r-noisy / r-serial / r-geometry / r-inexact, with the clear
//      values (format, float bits) seen.
//   X4: the ps41 draw's stencil / depth state and the D1a verdict (stencil writes nothing).
// Log every 150 recorded frames (logcat GTA4ND), per frame unless noted (R3's own counter line is
// "nd-r3/frame: n=.."):
//   nd-r3-dry/frame: frames=.. loads=.. old_path=<frames> m1: s1=.. oos=.. pred=novs:..,ps:..,vstex:..,
//     zw:..,nost:.. gate=f<code>:.. would=<fail 0> applied=.. frames_would=<%> frames_applied=<%>
//     c3: gbuf_frames=.. hit_frames=<%> load_slots=.. hit=.. miss=norec:..,serial:..,image:..,
//     format:..,rect:..,kind:.. x2: <reason>:<count>,.. resolve_clears=..
//   nd-r3 clear-values kind=<resolve|explicit> fmt=<VkFormat> bits=<4 x hex> n=.. exact_to=<fmt list>
//   nd-r3 ps41 st=<en>,<func>,<ref>,<mask>,<wmask>,<pass>,<fail>,<zfail>,<2s>,<ccw func>,<ccw pass>,
//     <ccw fail>,<ccw zfail>,<back wmask> depth=<en>/<func>/<write> target=c<mask>/ds<0|1>
//     d1=<D1a|D1b> (once per new state, and once per window)
//
// HOOKS (graphics_system.cpp; one byte / bool test each while the cvars are 0):
//   * NdR3Latch / NdR3EndFrame next to NdLaLatch / NdLaEndFrame; NdR3OracleOnSlotCompleted next
//     to NdLaOracleOnSlotCompleted; NdR3Release next to NdLaOracleRelease;
//   * the light-reuse gate (diagnostic block and real block): nd_r3_s1 = NdR3S1(...), the
//     diagnostic counts go to NdR3CountS1, the real block admits (nd_r3_m1_ & 1) && nd_r3_s1,
//     NdR3OracleNoteS1 before / NdR3M1Applied after ReuseNativeLightingAttachments;
//   * after the superset borrow: the oracle's S / V on draws (NdR3OracleCheck); the non-draw V
//     next to the R2 one; nd_after_draw: NdR3OracleAfterDraw; quest_fold_ok: !nd_r3_oracle_frame_;
//   * clear_materialize gate: NdR3MaterializeReject on every refusal (dry-run);
//   * RecordResolveClears (color, after the claim) and the explicit clear path: NdR3NoteClear*;
//   * color loadOp selection of a scope: NdR3C3Slot.
//
// Cvars (hot reload, default off):
//   gta4_quest_nd_loads          bit mask (nd_r3_common.h): 4 = M1 here; 1 C2 / 16 C1 in
//                                nd_r3_clears.inc; 2 C3, 8 W1 later phases
//   gta4_quest_nd_r3_dryrun      R3 counters above (no recording change)
//   gta4_quest_nd_r3_oracle N    O-M1 every N-th M1 frame; _flags see above

// The bits of gta4_quest_nd_loads, the shared per-frame latch g_nd_r3 (NdR3LatchFrame, R3
// nd_r3_clears.inc, runs before NdR3Latch) and the oracle protocol: quest/deferred/nd_r3_common.h.
#include "deferred/nd_r3_common.h"

// Defined here once (nd_r3_common.h); the other R3 items read it through g_nd_r3.loads.
REXCVAR_DEFINE_UINT32(gta4_quest_nd_loads, 12, "GTA IV/Graphics/Native Renderer",
                      "R3 LOADS items (quest/deferred/"
                      "nd_r3_common.h), bit mask: 1 C2 (with gta4_quest_clear_materialize), 2 C3, "
                      "4 M1 (a colorless stencil draw without PS / VS textures / depth writes, S1, "
                      "joins the open HDR scope: H1 + S1 + H2 one pass), 8 W1, 16 C1. 0 = today's path. Default 12 = M1 + W1 (both oracle-exact on the headset)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_nd_r3_dryrun, false, "GTA IV/Graphics/Native Renderer",
                    "R3: count M1 / C3 / clear-materialize candidates and log the ps41 stencil "
                    "state (logcat GTA4ND nd-r3); records nothing differently")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r3_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R3 O-M1: every N-th frame with M1 on, the H1..H2 region is recorded "
                      "again the old way (H1 | S1 | H2) into scratch images and compared bit for bit "
                      "with the merged pass (logcat GTA4ND nd-r3-oracle). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r3_oracle_flags, 0, "GTA IV/Graphics/Native Renderer",
                      "R3 O-M1: bit 1 both eyes every sample (default: left / right alternate), "
                      "bit 2 left eye only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdR3LogFrames = 150;
constexpr uint32_t kNdR3GateFails = 24;       // the light gate's fail codes 0..21 (+ spare)
// X2 reasons (NdR3MaterializeReject).
enum : uint32_t {
  kNdR3MatNoOwner = 1, kNdR3MatSelf, kNdR3MatOldFrame, kNdR3MatKindOther,
  kNdR3MatXNoRecord, kNdR3MatXNoisy, kNdR3MatXSerial, kNdR3MatDecode, kNdR3MatGeometry,
  kNdR3MatXInexact,
  kNdR3MatROk, kNdR3MatRNoRecord, kNdR3MatRNoisy, kNdR3MatRSerial, kNdR3MatRGeometry,
  kNdR3MatRInexact,
  kNdR3MatCount
};
constexpr const char* kNdR3MatNames[kNdR3MatCount] = {
    "-", "no-owner", "self", "old-frame", "kind-other", "x-norec", "x-noisy", "x-serial",
    "decode", "geometry", "x-inexact", "r-ok", "r-norec", "r-noisy", "r-serial", "r-geometry",
    "r-inexact"};
// C3 slot misses.
enum : uint32_t { kNdR3C3NoRecord, kNdR3C3Serial, kNdR3C3Image, kNdR3C3Format, kNdR3C3Rect,
                  kNdR3C3Count };
constexpr const char* kNdR3C3Names[kNdR3C3Count] = {"norec", "serial", "image", "format", "rect"};
// M1 predicate failures (NdR3S1).
enum : uint32_t { kNdR3S1Ok, kNdR3S1NoVs, kNdR3S1Ps, kNdR3S1VsTex, kNdR3S1DepthWrite,
                  kNdR3S1NoStencil, kNdR3S1Count };
constexpr const char* kNdR3S1Names[kNdR3S1Count] = {"ok", "novs", "ps", "vstex", "zw", "nost"};
}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdR3State {
  uint32_t loads = 0;
  bool dry = false;
  bool active = false;
  uint64_t latch_count = 0;
  // A full clear of a color surface (C3 dry-run, X2 / C2 forecast). Keyed by the surface
  // (pointer compared only, never dereferenced: serial + VkImage guard against reuse).
  struct KnownClear {
    uint64_t serial = 0;           // the surface's color writer serial right after the claim
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t bits[4] = {};
    bool full = false;             // whole logical surface
    uint8_t kind = 0;              // 1 resolve clear, 2 explicit clear
    uint32_t frame = 0;
    size_t command_index = SIZE_MAX;
  };
  std::unordered_map<const void*, KnownClear> clears;
  uint32_t frame = 0;              // submitted frame of the last latch (RecordNativeFrame)
  // Clear values seen (X2): kind, format, bits -> count.
  struct Value {
    uint8_t kind = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t bits[4] = {};
    uint64_t count = 0;
    std::string exact_to;          // destination formats QuestExactClearCopyValue accepted
  };
  std::vector<Value> values;
  // This frame.
  bool f_s1_seen = false, f_s1_would = false, f_s1_applied = false;
  bool f_c3_in = false, f_c3_done = false, f_c3_all_hit = true;
  uint32_t f_c3_last_index = 0;
  // ps41 state (X4): last logged key.
  uint64_t ps41_key = 0;
  bool ps41_window_logged = false;
  struct Window {
    uint64_t frames = 0, old_path = 0;
    uint64_t s1_seen = 0, s1_oos = 0, s1_would = 0, s1_applied = 0, s1_frames = 0,
             s1_frames_would = 0, s1_frames_applied = 0;
    std::array<uint64_t, kNdR3S1Count> s1_pred{};
    std::array<uint64_t, kNdR3GateFails> s1_gate{};
    uint64_t c3_frames = 0, c3_hit_frames = 0, c3_slots = 0, c3_hits = 0;
    std::array<uint64_t, kNdR3C3Count> c3_miss{};
    std::array<uint64_t, kNdR3MatCount> mat{};
    uint64_t resolve_clears = 0, explicit_clears = 0;
  } w;
  struct Oracle {
    VkImage hdr = VK_NULL_HANDLE, ds = VK_NULL_HANDLE;
    VkDeviceMemory hdr_memory = VK_NULL_HANDLE, ds_memory = VK_NULL_HANDLE;
    VkImageView hdr_view = VK_NULL_HANDLE, ds_view = VK_NULL_HANDLE;
    VkFormat hdr_format = VK_FORMAT_UNDEFINED, ds_format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    VkImageLayout hdr_layout = VK_IMAGE_LAYOUT_UNDEFINED, ds_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool failed = false;
    NativeUploadBuffer buffer{};   // per eye: H, H', S, S', Z, Z'
    bool coherent = true;
    uint64_t off[2][6] = {}, bytes[6] = {};
    enum class Phase : uint8_t { kIdle, kArmed, kInBlock, kDone } phase = Phase::kIdle;
    NativeSurfaceImage* real_hdr = nullptr;
    NativeSurfaceImage* real_ds = nullptr;
    NativeRenderingTarget block{};
    struct Entry {
      size_t index = 0;
      uint32_t count = 0;          // draws the visible path recorded with this head (0: none)
      bool recorded = false;
      bool s1 = false;             // an M1 draw: `target` is its target before the reuse
      uint8_t cx = 0;              // A cxmark mark (gta4_quest_cxmark_oracle: 1 own scope, 2 merged, 3 skipped)
      NativeRenderingTarget target{};
    };
    std::vector<Entry> entries;
    size_t s1_index = SIZE_MAX;    // the M1 draw the gate just admitted (NdR3OracleNoteS1)
    NativeRenderingTarget s1_pre{};
    uint32_t s1_cx = 0;            // The noted draw's cxmark control (0: an M1 draw)
    uint32_t cx_merged = 0, cx_ctl = 0, cx_skipped = 0;  // Cxmark entries of the block, control, replay skips
    uint32_t mask_barriers = 0;    // Attachment barriers between replay scopes (mask changes) of this sample
    // (quest/cxvs/cxvs_q3.inc, gta4_quest_cxvs_oracle): the mode this sample's replay ran with, its lamp VS2
    // / VS5 / VS6 draws that bound the vertex-module variant, and those that did not.
    uint32_t cxvs_mode = 0, cxvs_alt[3] = {}, cxvs_miss = 0;
    uint32_t scope_bits = 0;
    float win[2][4] = {};
    bool win_on = false;
    // Pending readback.
    bool pending = false;
    uint32_t pending_slot = 0, pending_frame = 0;
    uint64_t pending_latch = 0;
    uint32_t eyes = 0;             // bit 0 left, bit 1 right: chosen at S, read back at V
    uint32_t merged = 0, draws = 0, replayed = 0, scopes = 0;
    std::string right_note;
    uint64_t counter = 0, samples = 0;
    uint32_t rearms = 0;           // blocks without an S1 skipped this frame (re-armed)
    // --- per-sample provenance (R3 diagnosis: why a sample could be wrong) ---
    uint64_t consume_off = 0;      // 2 x 16 bytes after the eye regions: the consume texels
    uint64_t consumed_latch = 0;   // latch of the last consumption of the LEFT H' / D'
    uint64_t gap = 0;              // latches since then, at this sample's S (0: first use)
    uint32_t seed_idle = 0;        // Idle before the consume: bit 0 H', bit 1 D'
    uint64_t s_latch = 0;          // latch / submitted frame at S and at V (same frame)
    uint32_t s_frame = 0, v_frame = 0;
    uint32_t s_draw_bits = 0;      // NdEyeDrawInfo of the block scope at S (1 taped, 2 window)
    VkRect2D s_area[2] = {};       // the block scope's windows (left, right) at S
    float win_s[2][4] = {};        // NdEyeClipInfo at S
    bool win_s_on = false;
    std::string replay_note;       // per replay scope: c<colour>:<NdScopeInfo bits>@<areas>
    uint32_t replay_dead = 0;      // replay scopes dead (never begun: H' / D' not written)
    bool replay_area_ne = false;   // a replay scope's areas differ from the block scope's
    bool replay_fsr_ne = false;    // a colour replay scope's rate-map status differs from S
  } oracle;
};

// ---------------------------------------------------------------- frame --
// RecordNativeFrame, right after NdLaLatch.
void Gta4NativeGraphicsSystem::NdR3Latch(uint32_t submitted_frame) {
  nd_r3_m1_ = 0;
  nd_r3_dry_ = false;
  nd_r3_oracle_frame_ = false;
  const uint32_t loads = REXCVAR_GET(gta4_quest_nd_loads) | g_nd_r3_n2_loads;  // (+ N2-HDR, quest/nfg/n2_cvars.inc)
  const bool dry = REXCVAR_GET(gta4_quest_nd_r3_dryrun);
  const uint32_t oracle = REXCVAR_GET(gta4_quest_nd_r3_oracle);
  if (!loads && !dry && !oracle) {
    n2_clr_feed_ = false;  // (N2-CLR: no known-clear table this frame - its latch refuses CLR too, kRfLoads)
    if (nd_r3_ && nd_r3_->active) {
      nd_r3_->active = false;
      NdR3Log(true);
    }
    return;
  }
  if (!nd_r3_) nd_r3_ = std::make_shared<NdR3State>();
  NdR3State& s = *nd_r3_;
  ++s.latch_count;
  if (!s.active) {
    s.active = true;
    s.w = {};
    NdLog(fmt::format("nd-r3 on loads={:#x} dryrun={} oracle={} flags={:#x}", loads, dry ? 1 : 0,
                      oracle, REXCVAR_GET(gta4_quest_nd_r3_oracle_flags)));
  }
  s.loads = loads;
  s.dry = dry;
  s.frame = submitted_frame;
  s.f_s1_seen = s.f_s1_would = s.f_s1_applied = false;
  s.f_c3_in = s.f_c3_done = false;
  s.f_c3_all_hit = true;
  s.f_c3_last_index = 0;
  ++s.w.frames;
  // R1 O-V and R2 O0 frames keep the old path.
  const bool old_path = nd_ov_frame_ || nd_la_oracle_frame_;
  if (old_path) ++s.w.old_path;
  // (NdR3Want: the latched bit, not forced to today's path by another oracle this frame.)
  if (NdR3Want(kNdR3LoadM1) && !old_path) nd_r3_m1_ |= 1u;
  if (dry) {
    nd_r3_m1_ |= 2u;
    nd_r3_dry_ = true;
  }
  // the table is fed only while the dry-run is on, or N2-CLR (gta4_quest_n2 bit 8: n2_clr_feed_) uses it
  if (!dry && !n2_clr_feed_) s.clears.clear();
  NdR3State::Oracle& o = s.oracle;
  o.phase = NdR3State::Oracle::Phase::kIdle;
  if (o.pending && s.latch_count - o.pending_latch > 8) {
    o.pending = false;
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason=lost", o.pending_frame));
  }
  if (oracle && (nd_r3_m1_ & 1u) && !o.failed && !o.pending && ++o.counter % oracle == 0) {
    nd_r3_oracle_frame_ = true;
    nd_la_frame_ = nd_eo_frame_ = false;  // both paths draw the marks (R2 L-a off this frame)
    // quest_fold_ok is false on this frame: C1 / C2 run today's path (oracle protocol).
    g_nd_r3.reference_mask |= kNdR3LoadC1 | kNdR3LoadC2;
    o.phase = NdR3State::Oracle::Phase::kArmed;
    o.entries.clear();
    o.s1_index = SIZE_MAX;
    o.real_hdr = o.real_ds = nullptr;
    o.merged = 0;
    o.cx_merged = o.cx_ctl = 0;
    o.s1_cx = 0;
    o.rearms = 0;
  }
}

// RecordNativeFrame exit (scope exit next to NdLaEndFrame).
void Gta4NativeGraphicsSystem::NdR3EndFrame() {
  if (!nd_r3_ || !nd_r3_->active) return;
  NdR3State& s = *nd_r3_;
  if (nd_r3_oracle_frame_ && (s.oracle.phase == NdR3State::Oracle::Phase::kArmed ||
                              s.oracle.phase == NdR3State::Oracle::Phase::kInBlock)) {
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason={}", s.oracle.counter,
                      s.oracle.phase == NdR3State::Oracle::Phase::kInBlock ? "open-block"
                      : s.oracle.rearms                                    ? "no-merge"
                                                                           : "no-block"));
    s.oracle.entries.clear();
  }
  s.oracle.phase = NdR3State::Oracle::Phase::kIdle;
  nd_r3_oracle_frame_ = false;
  if (s.f_s1_seen) ++s.w.s1_frames;
  if (s.f_s1_would) ++s.w.s1_frames_would;
  if (s.f_s1_applied) ++s.w.s1_frames_applied;
  if (s.f_c3_in) {
    ++s.w.c3_frames;
    if (s.f_c3_all_hit) ++s.w.c3_hit_frames;
  }
  nd_r3_m1_ = 0;
  nd_r3_dry_ = false;
  if (s.w.frames >= kNdR3LogFrames) NdR3Log(false);
}

void Gta4NativeGraphicsSystem::NdR3Log(bool final_flush) {
  if (!nd_r3_) return;
  NdR3State& s = *nd_r3_;
  NdR3State::Window& w = s.w;
  if (!w.frames) return;
  const double n = double(w.frames);
  const auto pf = [&](uint64_t v) { return fmt::format("{:.2f}", double(v) / n); };
  const auto pct = [](uint64_t a, uint64_t b) {
    return b ? fmt::format("{:.1f}%", 100.0 * double(a) / double(b)) : std::string("-");
  };
  std::string pred, gate, miss, mat;
  for (uint32_t i = 1; i < kNdR3S1Count; ++i)
    if (w.s1_pred[i]) pred += fmt::format("{}{}:{}", pred.empty() ? "" : ",", kNdR3S1Names[i], pf(w.s1_pred[i]));
  for (uint32_t i = 1; i < kNdR3GateFails; ++i)
    if (w.s1_gate[i]) gate += fmt::format("{}f{}:{}", gate.empty() ? "" : ",", i, pf(w.s1_gate[i]));
  for (uint32_t i = 0; i < kNdR3C3Count; ++i)
    if (w.c3_miss[i]) miss += fmt::format("{}{}:{}", miss.empty() ? "" : ",", kNdR3C3Names[i], pf(w.c3_miss[i]));
  for (uint32_t i = 1; i < kNdR3MatCount; ++i)
    if (w.mat[i]) mat += fmt::format("{}{}:{}", mat.empty() ? "" : ",", kNdR3MatNames[i], pf(w.mat[i]));
  NdLog(fmt::format(
      "nd-r3-dry/frame: frames={} loads={:#x} dry={} old_path={} m1: s1={} oos={} pred={} gate={} would={} "
      "applied={} frames_would={} frames_applied={} c3: gbuf_frames={} hit_frames={} load_slots={} "
      "hit={} miss={} x2: {} resolve_clears={} explicit_clears={}{}",
      w.frames, s.loads, s.dry ? 1 : 0, w.old_path, pf(w.s1_seen), pf(w.s1_oos),
      pred.empty() ? "-" : pred, gate.empty() ? "-" : gate, pf(w.s1_would), pf(w.s1_applied),
      pct(w.s1_frames_would, w.frames), pct(w.s1_frames_applied, w.frames), w.c3_frames,
      pct(w.c3_hit_frames, w.c3_frames), pf(w.c3_slots), pf(w.c3_hits), miss.empty() ? "-" : miss,
      mat.empty() ? "-" : mat, pf(w.resolve_clears), pf(w.explicit_clears),
      final_flush ? " (off)" : ""));
  for (const NdR3State::Value& v : s.values) {
    NdLog(fmt::format("nd-r3 clear-values kind={} fmt={} bits={:08X},{:08X},{:08X},{:08X} n={} "
                      "exact_to={}",
                      v.kind == 1 ? "resolve" : "explicit", uint32_t(v.format), v.bits[0], v.bits[1],
                      v.bits[2], v.bits[3], v.count, v.exact_to.empty() ? "-" : v.exact_to));
  }
  s.values.clear();
  s.ps41_window_logged = false;
  w = {};
}

// ---------------------------------------------------------------- M1 --
// The reuse gate, before the light marks' diagnostic block (nd_r3_m1_ != 0, draws only).
bool Gta4NativeGraphicsSystem::NdR3S1(const NativeCommand& command,
                                      const NativeRenderingTarget& target, bool rendering) {
  NdR3State& s = *nd_r3_;
  if (s.dry && NdIsPs41(command)) NdR3LogPs41(command, target);
  if (target.color_attachment_mask || !target.depth_stencil_attachment_active ||
      !target.depth_surface || !(target.depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ||
      target.width < 1024 || target.is_reflection || target.uses_presenter ||
      command.lighting.role != LightPassRole::kNone || !command.pipeline_state)
    return false;
  const auto* vs = command.pipeline_state->vertex_shader_resource;
  const NativeFixedFunctionState& fixed = command.fixed_function_state;
  uint32_t why = kNdR3S1Ok;
  if (!vs) why = kNdR3S1NoVs;
  else if (command.pipeline_state->pixel_shader_resource) why = kNdR3S1Ps;
  else if (vs->used_texture_mask || vs->override_used_texture_mask) why = kNdR3S1VsTex;
  else if (fixed.depth_write_enable) why = kNdR3S1DepthWrite;
  else if (!fixed.stencil_enable) why = kNdR3S1NoStencil;
  if (s.dry) {
    // Pixel-shader draws on such targets are not S1-like: count only the shader-less ones.
    if (why != kNdR3S1Ps) {
      ++s.w.s1_seen;
      s.f_s1_seen = true;
      ++s.w.s1_pred[why];
      if (why == kNdR3S1Ok && !rendering) ++s.w.s1_oos;
    }
  }
  return why == kNdR3S1Ok;
}

// The diagnostic block of the gate computed `fail` (0 = ReuseNativeLightingAttachments would
// admit it) for an M1 candidate in an open scope.
void Gta4NativeGraphicsSystem::NdR3CountS1(uint32_t fail) {
  NdR3State& s = *nd_r3_;
  if (!s.dry) return;
  ++s.w.s1_gate[std::min(fail, kNdR3GateFails - 1)];
  if (!fail) {
    ++s.w.s1_would;
    s.f_s1_would = true;
  }
}

void Gta4NativeGraphicsSystem::NdR3M1Applied(size_t command_index) {
  NdR3State& s = *nd_r3_;
  (void)command_index;
  ++s.w.s1_applied;
  s.f_s1_applied = true;
}

// X4: the ps41 draw's stencil state.
void Gta4NativeGraphicsSystem::NdR3LogPs41(const NativeCommand& command,
                                           const NativeRenderingTarget& target) {
  NdR3State& s = *nd_r3_;
  const NativeFixedFunctionState& f = command.fixed_function_state;
  const uint32_t v[] = {f.stencil_enable, f.stencil_function, f.stencil_reference, f.stencil_mask,
                        f.stencil_write_mask, f.stencil_pass, f.stencil_fail, f.stencil_depth_fail,
                        f.two_sided_stencil, f.ccw_stencil_function, f.ccw_stencil_pass,
                        f.ccw_stencil_fail, f.ccw_stencil_depth_fail, f.back_stencil_write_mask,
                        f.depth_enable, f.depth_function, f.depth_write_enable,
                        target.color_attachment_mask, target.depth_stencil_attachment_active ? 1u : 0u};
  uint64_t key = 0xCBF29CE484222325ull;
  for (const uint32_t x : v) key = (key ^ x) * 0x100000001B3ull;
  if (key == s.ps41_key && s.ps41_window_logged) return;
  s.ps41_key = key;
  s.ps41_window_logged = true;
  // D1a: the stencil test writes nothing (off, write masks 0, or every op KEEP on the faces used).
  const bool front_keep = f.stencil_pass == 0 && f.stencil_fail == 0 && f.stencil_depth_fail == 0;
  const bool back_keep =
      !f.two_sided_stencil ||
      (f.ccw_stencil_pass == 0 && f.ccw_stencil_fail == 0 && f.ccw_stencil_depth_fail == 0);
  const bool front_none = f.stencil_write_mask == 0 || front_keep;
  const bool back_none = !f.two_sided_stencil || f.back_stencil_write_mask == 0 || back_keep;
  const bool d1a = !f.stencil_enable || (front_none && back_none);
  NdLog(fmt::format("nd-r3 ps41 st={},{},{},{:X},{:X},{},{},{},{},{},{},{},{},{:X} depth={}/{}/{} "
                    "target=c{:X}/ds{} d1={}",
                    v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12],
                    v[13], v[14], v[15], v[16], v[17], v[18], d1a ? "D1a" : "D1b"));
}

// ---------------------------------------------------------------- C3 / X2 --
// RecordResolveClears (color aspect, right after the kResolveClear claim).
void Gta4NativeGraphicsSystem::NdR3NoteResolveClear(const NativeSurfaceImage& surface,
                                                    const uint32_t bits[4], bool full,
                                                    size_t command_index) {
  NdR3State& s = *nd_r3_;
  ++s.w.resolve_clears;
  NdR3NoteClear(surface, 1, bits, full, command_index);
}

// The explicit clear path (after the kExplicitClear claim of slot `index`): the same
// whole-surface test as the T4 clear_materialize record.
void Gta4NativeGraphicsSystem::NdR3NoteExplicitClear(const NativeSurfaceImage& surface,
                                                     const ClearCommand& clear,
                                                     const NativeRenderingTarget& target,
                                                     uint32_t index, size_t command_index) {
  NdR3State& s = *nd_r3_;
  ++s.w.explicit_clears;
  const bool full = target.color_views[index] && (target.color_attachment_mask & (1u << index)) &&
                    clear.left <= 0 && clear.top <= 0 &&
                    clear.right >= int32_t(target.logical_width) &&
                    clear.bottom >= int32_t(target.logical_height) &&
                    target.logical_width >= surface.logical_width &&
                    target.logical_height >= surface.logical_height &&
                    target.width == surface.width && target.height == surface.height &&
                    !surface.is_reflection;
  NdR3NoteClear(surface, 2, clear.color_bits, full, command_index);
}

void Gta4NativeGraphicsSystem::NdR3NoteClear(const NativeSurfaceImage& surface, uint8_t kind,
                                             const uint32_t bits[4], bool full,
                                             size_t command_index) {
  NdR3State& s = *nd_r3_;
  NdR3State::KnownClear& k = s.clears[&surface];
  k.serial = surface.aspect_content.color.writer_serial;
  k.image = surface.resource.image;
  k.format = surface.format;
  std::copy(bits, bits + 4, k.bits);
  k.full = full;
  k.kind = kind;
  k.frame = s.frame;
  k.command_index = command_index;
  if (s.clears.size() > 4096) s.clears.clear();  // (never in practice: a few dozen surfaces)
  // X2 value list (full clears only, 16 distinct per window).
  if (!full) return;
  for (NdR3State::Value& v : s.values) {
    if (v.kind == kind && v.format == surface.format && std::equal(bits, bits + 4, v.bits)) {
      ++v.count;
      return;
    }
  }
  if (s.values.size() >= 16) return;
  NdR3State::Value v;
  v.kind = kind;
  v.format = surface.format;
  std::copy(bits, bits + 4, v.bits);
  v.count = 1;
  for (const VkFormat to : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM,
                            VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_R16G16B16A16_SFLOAT,
                            VK_FORMAT_R32G32B32A32_SFLOAT}) {
    std::array<float, 4> value{};
    if (QuestExactClearCopyValue(surface.format, to, bits, value))
      v.exact_to += fmt::format("{}{}", v.exact_to.empty() ? "" : "/", uint32_t(to));
  }
  s.values.push_back(std::move(v));
}

// The color loadOp loop of a scope begin (every slot, in slot order).
void Gta4NativeGraphicsSystem::NdR3C3Slot(const NativeRenderingTarget& target, uint32_t index,
                                          const NativeSurfaceImage* surface,
                                          VkAttachmentLoadOp load) {
  NdR3State& s = *nd_r3_;
  if (s.f_c3_done) return;
  const bool gbuf = std::popcount(target.color_attachment_mask) >= 3 &&
                    target.depth_stencil_attachment_active && target.width >= 1024 &&
                    !target.is_reflection && !target.uses_presenter;
  if (!gbuf) {
    if (s.f_c3_in) s.f_c3_done = true;  // the first G-buffer scope has begun before
    return;
  }
  if (s.f_c3_in && index <= s.f_c3_last_index) {  // a second G-buffer scope: only the first counts
    s.f_c3_done = true;
    return;
  }
  s.f_c3_in = true;
  s.f_c3_last_index = index;
  if (!surface || load != VK_ATTACHMENT_LOAD_OP_LOAD) return;
  ++s.w.c3_slots;
  uint32_t miss = kNdR3C3Count;
  const auto it = s.clears.find(surface);
  if (it == s.clears.end()) miss = kNdR3C3NoRecord;
  else if (it->second.serial != surface->aspect_content.color.writer_serial) miss = kNdR3C3Serial;
  else if (it->second.image != surface->resource.image) miss = kNdR3C3Image;
  else if (it->second.format != surface->format) miss = kNdR3C3Format;
  else if (!it->second.full) miss = kNdR3C3Rect;
  if (miss == kNdR3C3Count) {
    ++s.w.c3_hits;
  } else {
    ++s.w.c3_miss[miss];
    s.f_c3_all_hit = false;
  }
}

// The T4 clear_materialize gate refused (or did not reach) the load-op CLEAR for slot `index`
// (called only on the refusing paths; the accepted path `continue`s before). Recomputes the
// gate's tests in order and, for a kResolveClear owner (the C2 case: the gate wants
// kExplicitClear), the verdict the C2 extension would give from the known-clear table.
void Gta4NativeGraphicsSystem::NdR3MaterializeReject(
    const NativePlacementOwner* owner, const NativeSurfaceImage& destination,
    const SurfaceDescriptor& descriptor, const NativeRenderingTarget& target,
    uint32_t submitted_frame, size_t command_index, bool record_found, uint64_t record_serial,
    bool quiet) {
  NdR3State& s = *nd_r3_;
  uint32_t why = 0;
  // The geometry / path test of the gate (texel copy, same size, single sample).
  const auto geometry = [&](const NativeSurfaceImage& source, uint32_t& decode) {
    GuestSurfaceView destination_view{};
    if (!DecodeGuestSurfaceView(descriptor, false, destination_view)) {
      decode = 1;
      return false;
    }
    const bool same_view = owner->view == destination_view;
    const bool by_copy = REXCVAR_GET(gta4_native_materialize_by_copy) && same_view &&
                         source.format == destination.format;
    const bool texel_copy =
        !by_copy &&
        !RequiresNativeResolveScaleConversion(source.width, source.height, destination.width,
                                              destination.height) &&
        CanDirectlyMaterializePhysicalSamples(same_view, uint32_t(source.samples),
                                              uint32_t(destination.samples));
    return !source.is_reflection && !destination.is_reflection &&
           source.aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
           destination.aspect == VK_IMAGE_ASPECT_COLOR_BIT && source.ever_written &&
           GetGuestPlacementKey(owner->view) == GetGuestPlacementKey(destination_view) &&
           texel_copy && source.samples == VK_SAMPLE_COUNT_1_BIT &&
           destination.samples == VK_SAMPLE_COUNT_1_BIT && source.width == destination.width &&
           source.height == destination.height && target.width == destination.width &&
           target.height == destination.height && !target.uses_presenter && !target.is_reflection;
  };
  if (!owner) {
    why = kNdR3MatNoOwner;
  } else if (!owner->image || owner->image == &destination) {
    why = kNdR3MatSelf;
  } else if (owner->frame != submitted_frame) {
    why = kNdR3MatOldFrame;
  } else if (owner->write_kind == NativePlacementOwner::WriteKind::kResolveClear) {
    // C2 forecast: a record of this resolve clear, nothing writing in between, same serial.
    const NativeSurfaceImage& source = *owner->image;
    const auto it = s.clears.find(&source);
    if (it == s.clears.end() || !it->second.full || it->second.kind != 1 ||
        it->second.frame != s.frame) {
      why = kNdR3MatRNoRecord;
    } else {
      const NdR3State::KnownClear& k = it->second;
      bool noisy = k.command_index == SIZE_MAX || k.command_index >= command_index;
      for (size_t between = noisy ? command_index : k.command_index + 1;
           !noisy && between < command_index && between < current_frame_.size(); ++between) {
        const CommandType type = Lite(between).type;
        // (S2: a carrier of G natives is G draws; an atlas carrier keeps today's reading)
        noisy = type == CommandType::kDrawPrimitive || type == CommandType::kDrawPrimitiveUp ||
                type == CommandType::kDrawIndexedPrimitive || type == CommandType::kResolve ||
                type == CommandType::kClear ||
                (type == kQuestNdpCarrierCommand && (CmdC(between).quest_ndp_flags & quest_ndp::kCarrierG));
      }
      uint32_t decode = 0;
      std::array<float, 4> value{};
      if (noisy) why = kNdR3MatRNoisy;
      else if (owner->serial != k.serial || source.aspect_content.color.writer_serial != k.serial)
        why = kNdR3MatRSerial;
      else if (!geometry(source, decode)) why = decode ? kNdR3MatDecode : kNdR3MatRGeometry;
      else if (!QuestExactClearCopyValue(source.format, destination.format, k.bits, value))
        why = kNdR3MatRInexact;
      else why = kNdR3MatROk;
    }
  } else if (owner->write_kind != NativePlacementOwner::WriteKind::kExplicitClear) {
    why = kNdR3MatKindOther;
  } else if (!record_found) {
    why = kNdR3MatXNoRecord;
  } else if (!quiet) {
    why = kNdR3MatXNoisy;
  } else if (owner->serial != record_serial ||
             owner->image->aspect_content.color.writer_serial != record_serial) {
    why = kNdR3MatXSerial;
  } else {
    uint32_t decode = 0;
    why = geometry(*owner->image, decode) ? kNdR3MatXInexact
                                          : (decode ? kNdR3MatDecode : kNdR3MatGeometry);
  }
  ++s.w.mat[why];
}

// ---------------------------------------------------------------- O-M1 --
// The M1 draw about to borrow the scope (oracle frame): its own target for the old-path replay.
void Gta4NativeGraphicsSystem::NdR3OracleNoteS1(size_t command_index,
                                                const NativeRenderingTarget& target, uint32_t cx) {
  NdR3State::Oracle& o = nd_r3_->oracle;
  o.s1_index = command_index;
  o.s1_pre = target;
  o.s1_cx = cx;  // (cxmark: 1 own colourless target, 2 the merged target = null control, 3 skipped in the replay)
}

// due: 0 nothing, 1 S (snapshot before this draw), 2 V (old-path replay before this command).
// target: the draw's target (after the reuse / borrow; null for a non-draw command).
uint32_t Gta4NativeGraphicsSystem::NdR3OracleCheck(VkCommandBuffer command_buffer,
                                                   const NativeCommand& command,
                                                   const NativeRenderingTarget* target,
                                                   size_t command_index, bool in_scope,
                                                   bool diag) {
  (void)command;  // (every draw type of the block is replayed: indexed, non-indexed, UP)
  NdR3State::Oracle& o = nd_r3_->oracle;
  using Phase = NdR3State::Oracle::Phase;
  const auto skip = [&](const char* reason) {
    o.phase = Phase::kDone;
    o.entries.clear();
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason={}", o.counter, reason));
    return 0u;
  };
  const auto entry = [&] {
    NdR3State::Oracle::Entry& e = o.entries.emplace_back();
    e.index = command_index;
    e.s1 = o.s1_index == command_index;
    e.target = e.s1 ? o.s1_pre : *target;
    if (e.s1) ++o.merged;
    e.cx = e.s1 ? uint8_t(o.s1_cx) : uint8_t(0);
    if (e.cx) {
      ++o.cx_merged;
      o.cx_ctl = e.cx;
    }
  };
  if (o.phase == Phase::kArmed) {
    if (!target || !in_scope) return 0;  // the block's scope is not open yet: its content is not settled
    const NativeSurfaceImage* hdr = target->color_surfaces[0];
    if (target->color_attachment_mask != 1u || !hdr ||
        hdr->format != VK_FORMAT_R16G16B16A16_SFLOAT || target->width < 1024 ||
        target->is_reflection || target->uses_presenter || !target->depth_surface ||
        !target->depth_stencil_attachment_active ||
        target->samples != VK_SAMPLE_COUNT_1_BIT ||
        !(target->depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT))
      return 0;  // not the eye HDR block: keep waiting
    if (diag) return skip("diag");
#if REX_PLATFORM_ANDROID
    o.scope_bits = quest_stereo::NdScopeInfo(command_buffer);  // the block's scope is still open
    if (o.scope_bits & kNdScopeMultiview) return skip("multiview");
    {
      // Provenance: the block scope's stereo areas (left area / right replay area, the
      // windows its draws are clamped to) and this frame's eye windows, compared at V.
      float left_block[28], right_block[28];
      o.s_area[0] = o.s_area[1] = VkRect2D{};
      o.s_draw_bits = quest_stereo::NdEyeDrawInfo(command_buffer, &o.s_area[0], &o.s_area[1],
                                                  left_block, right_block);
      float right_offset[4];
      o.win_s_on = quest_stereo::NdEyeClipInfo(right_offset, o.win_s[0], o.win_s[1]);
    }
#else
    (void)command_buffer;
    o.scope_bits = o.s_draw_bits = 0;
    o.win_s_on = false;
#endif
    o.s_latch = nd_r3_->latch_count;
    o.s_frame = nd_r3_->frame;
    o.block = *target;
    o.real_hdr = target->color_surfaces[0];
    o.real_ds = target->depth_surface;
    o.entries.clear();
    o.merged = 0;
    o.cx_merged = o.cx_ctl = 0;
    entry();
    o.phase = Phase::kInBlock;
    return 1;
  }
  if (o.phase != Phase::kInBlock) return 0;
  if (target && NativeRenderingAttachmentsEqual(*target, o.block) &&
      target->temporal_shader == o.block.temporal_shader) {
    if (diag) return skip("diag");
    entry();
    return 0;
  }
  // V: this command is outside the block.
  if (!o.merged) {
    // No S1 joined this block (an earlier eye HDR + depth-stencil scope than H1, or the gate
    // refused S1): nothing to compare here; wait for the next block (its S snapshots again).
    o.entries.clear();
    if (++o.rearms <= 6) {
      o.phase = Phase::kArmed;
      return 0;
    }
    return skip("no-merge");
  }
  o.phase = Phase::kDone;
  return 2;
}

// nd_after_draw: what the visible path recorded for the entry's head.
void Gta4NativeGraphicsSystem::NdR3OracleAfterDraw(size_t command_index, size_t count,
                                                   bool recorded) {
  NdR3State::Oracle& o = nd_r3_->oracle;
  if (o.phase != NdR3State::Oracle::Phase::kInBlock || o.entries.empty() ||
      o.entries.back().index != command_index)
    return;
  o.entries.back().count = uint32_t(count);
  o.entries.back().recorded = recorded;
}

bool Gta4NativeGraphicsSystem::NdR3OracleEnsure(uint32_t eyes) {
  NdR3State::Oracle& o = nd_r3_->oracle;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const uint32_t w = o.real_hdr->width, h = o.real_hdr->height;
  if (o.hdr && (o.width != w || o.height != h || o.hdr_format != o.real_hdr->format ||
                o.ds_format != o.real_ds->format))
    NdR3OracleDestroy();
  if (!o.hdr) {
    // Through the device functions the stereo layer hooks: eye-size images get twins.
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
        !make(o.ds_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, ds_aspect, o.ds,
              o.ds_memory, o.ds_view)) {
      NdR3OracleDestroy();
      o.failed = true;
      NdLog("nd-r3-oracle: scratch image creation failed (oracle off)");
      return false;
    }
    o.hdr_layout = o.ds_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    o.consumed_latch = 0;  // (fresh images:  "seen" starts at their first use)
    NdLog(fmt::format("nd-r3-oracle: scratch images {}x{} hdr={} ds={}", w, h,
                      uint32_t(o.hdr_format), uint32_t(o.ds_format)));
  }
  const uint64_t px = uint64_t(w) * h;
  const uint32_t zb = NdLaDepthBytes(o.ds_format);
  if (!zb) return false;
  const uint64_t sizes[6] = {px * 8, px * 8, px, px, px * zb, px * zb};
  uint64_t total = 0;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    for (uint32_t i = 0; i < 6; ++i) {
      o.off[eye][i] = total;
      o.bytes[i] = sizes[i];
      total = NdLaAlign(total + sizes[i], 256);
    }
  }
  o.consume_off = total;  // NdR3OracleS: the two consume texels (H', D'), 16 bytes each
  total += 256;
  if (!o.buffer.buffer || o.buffer.capacity < total) {
    if (o.buffer.buffer) DestroyNativeUploadBuffer(o.buffer);
    o.buffer = NativeUploadBuffer{};
    if (!CreateNativeUploadBuffer(NdLaAlign(total, 1u << 20), o.buffer, true)) {
      o.buffer = NativeUploadBuffer{};
      return false;
    }
    o.coherent = (vulkan_device->memory_types().host_coherent & (1u << o.buffer.memory_type)) != 0;
    NdLog(fmt::format("nd-r3-oracle: readback buffer {} MB", o.buffer.capacity >> 20));
  }
  return true;
}

// The eyes this sample reads back (bit 0 left, bit 1 right).
uint32_t Gta4NativeGraphicsSystem::NdR3OracleEyes() const {
  const uint32_t flags = REXCVAR_GET(gta4_quest_nd_r3_oracle_flags);
  if (flags & 4u) return 1u;
  if (flags & 2u) return 3u;
  return (nd_r3_->oracle.samples & 1u) ? 2u : 1u;
}

// S (the caller ended the scope): HDR -> H', depth-stencil -> D' (image -> image; the stereo
// tape repeats both copies on the right eye's twins).
void Gta4NativeGraphicsSystem::NdR3OracleS(VkCommandBuffer command_buffer) {
  NdR3State::Oracle& o = nd_r3_->oracle;
  using Phase = NdR3State::Oracle::Phase;
  const auto skip = [&](const char* reason) {
    o.phase = Phase::kDone;
    o.entries.clear();
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason={}", o.counter, reason));
  };
  o.eyes = NdR3OracleEyes();  // fixed for this sample: the buffer layout follows it
  if (!o.real_hdr || !o.real_ds || o.real_hdr->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      o.real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED || !NdR3OracleEnsure(o.eyes))
    return skip("objects");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageAspectFlags ds_aspect =
      o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  // Dead skip (stereo_tape.cpp dead::; the defect of the R3 first run): H' / D' are eye images,
  // and an eye image no draw / transfer / readback consumed for 120 frames is
  // idle: the seed copies below would be SKIPPED and the replay scope at V dead-skipped (both
  // eyes), so the readback compares the merged picture with H' / D' of an older sample. The
  // oracle is off between the settings of r3_run.sh (>= 12 s) and the right-eye readback
  // consumes only the TWINS (WCopyImageToBuffer -> dead::ConsumeImage(twin)), so the first R
  // and the first L sample after every pause came out "all different". A 1-texel readback of
  // each (dead::ConsumeImage of the left image, as nd_dual_record.inc ConsumeTexel) marks them
  // consumed this frame first; the idle state before it is logged (seed_idle=), and a scratch
  // image still idle after it refuses the sample (reason=seed-idle).
  const auto idle_bits = [&]() -> uint32_t {
    uint32_t bits = 0;
#if REX_PLATFORM_ANDROID
    VkRenderingAttachmentInfo a{};
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    a.imageView = o.hdr_view;
    a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo d = a;
    d.imageView = o.ds_view;
    d.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {{0, 0}, {o.width, o.height}};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &a;
    if (quest_stereo::GetScopeTreatment(command_buffer, info).dead_skip) bits |= 1u;
    info.colorAttachmentCount = 0;
    info.pColorAttachments = nullptr;
    info.pDepthAttachment = (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &d : nullptr;
    info.pStencilAttachment = (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &d : nullptr;
    if (quest_stereo::GetScopeTreatment(command_buffer, info).dead_skip) bits |= 2u;
#endif
    return bits;
  };
  NdR3State& s = *nd_r3_;
  o.seed_idle = idle_bits();
  o.gap = o.consumed_latch ? s.latch_count - o.consumed_latch : 0;
  {
    const struct { VkImage image; VkImageAspectFlags aspect; } consume[2] = {
        {o.hdr, VK_IMAGE_ASPECT_COLOR_BIT},
        {o.ds, (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                       : VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)}};
    for (uint32_t k = 0; k < 2; ++k) {
      // (The content read is irrelevant: the image is re-seeded right below.)
      NdLaBarrier(dfn, command_buffer, consume[k].image, k ? ds_aspect : VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT);
      VkBufferImageCopy texel{};
      texel.bufferOffset = o.consume_off + 16u * k;
      texel.imageSubresource = {consume[k].aspect, 0, 0, 1};
      texel.imageExtent = {1, 1, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, consume[k].image,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer.buffer, 1, &texel);
    }
    o.hdr_layout = o.ds_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    o.consumed_latch = s.latch_count;
  }
  if (const uint32_t still = idle_bits()) {
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason=seed-idle still={} seed_idle={} gap={}",
                      o.counter, still, o.seed_idle, o.gap));
    o.phase = Phase::kDone;
    o.entries.clear();
    return;
  }
  const NativeImageLayoutSynchronization hdr_sync =
      ImageLayoutSynchronization(o.real_hdr->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization ds_sync = ImageLayoutSynchronization(o.real_ds->layout, ds_aspect);
  NdLaBarrier(dfn, command_buffer, o.real_hdr->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              o.real_hdr->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hdr_sync.stages, hdr_sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.real_ds->resource.image, ds_aspect, o.real_ds->layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ds_sync.stages, ds_sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  // H' / D': whatever they held (the previous sample's readback copies, or a failed replay).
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

// V (the caller ended the scope): the old-path replay of the region into H' / D', then the
// readback copies of the selected eyes.
void Gta4NativeGraphicsSystem::NdR3OracleV(VkCommandBuffer command_buffer) {
  NdR3State& s = *nd_r3_;
  NdR3State::Oracle& o = s.oracle;
  if (o.entries.empty() || o.hdr_layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      !o.buffer.buffer || !o.real_hdr || !o.real_ds) {
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason=no-s", o.counter));
    o.entries.clear();
    return;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags ds_aspect =
      o.real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  // --- suspend the per-draw hooks (as NdLaOracleV) ---
  const bool saved_frame_active = nd_frame_active_, saved_light = nd_light_frame_,
             saved_census = nd_census_frame_, saved_stats = nd_stats_frame_;
  quest_ndp::NdpId saved_r7 = nd_r7_draw_;
  quest_ndp::NdpId saved_e9_skip = nd_e9_skip_;
  quest_ndp::NdpId saved_e9_head = nd_e9_head_;
  // (Also the E8 per-eye cull draw and the census query draw, as nd_dual_record.inc
  // NdDrSuspendHooks: a stale pointer equal to a replayed head would take their paths.)
  quest_ndp::NdpId saved_cull = nd_cull_draw_;
  quest_ndp::NdpId saved_v2_query = nd_v2_query_;
  nd_frame_active_ = nd_light_frame_ = nd_census_frame_ = nd_stats_frame_ = false;
  nd_r7_draw_ = nd_e9_skip_ = nd_e9_head_ = nd_cull_draw_ = nd_v2_query_ = nullptr;
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  // --- the old scopes on H' / D': a new scope whenever the attachment set changes ---
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = o.hdr_view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth = colour;
  depth.imageView = o.ds_view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  bool open = false;
  uint32_t open_mask = 0;
  o.v_frame = s.frame;
  o.replay_note.clear();
  o.replay_dead = 0;
  o.replay_area_ne = o.replay_fsr_ne = false;
  const auto same_rect = [](const VkRect2D& x, const VkRect2D& y) {
    return x.offset.x == y.offset.x && x.offset.y == y.offset.y &&
           x.extent.width == y.extent.width && x.extent.height == y.extent.height;
  };
  const auto rect_text = [](const VkRect2D& r) {
    return fmt::format("{},{},{},{}", r.offset.x, r.offset.y, r.offset.x + int32_t(r.extent.width),
                       r.offset.y + int32_t(r.extent.height));
  };
  const auto begin = [&](uint32_t color_mask) {
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {{0, 0}, {o.width, o.height}};
    info.layerCount = 1;
    info.colorAttachmentCount = color_mask ? 1u : 0u;
    info.pColorAttachments = color_mask ? &colour : nullptr;
    info.pDepthAttachment = (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
    info.pStencilAttachment = (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
    // Provenance of this replay scope (logged per sample): the stereo treatment it gets (
    // dead, eye kind, left area / right replay area) and, once begun, NdScopeInfo (rate map,
    // window, VRS level). Compared with the block scope at S: the old path's scopes must get
    // the merged scope's treatment (the M1 gate's SameScopeTreatment, proof E1 (4)).
    const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
    dfn.vkCmdBeginRendering(command_buffer, &info);
    open = true;
    open_mask = color_mask;
    ++o.scopes;
    VkRect2D win_rect[2] = {};
#if REX_PLATFORM_ANDROID
    const uint32_t bits = quest_stereo::NdScopeInfo(command_buffer);
    float left_block[28], right_block[28];
    const uint32_t draw_bits = quest_stereo::NdEyeDrawInfo(command_buffer, &win_rect[0], &win_rect[1],
                                                           left_block, right_block);
#else
    const uint32_t bits = 0, draw_bits = 0;
#endif
    if (t.dead_skip || (bits & kNdScopeDead)) ++o.replay_dead;
    // The windows (left / right) of this replay scope = those of the block scope at S.
    if ((draw_bits & 3u) != (o.s_draw_bits & 3u) ||
        ((draw_bits & 2u) && (!same_rect(win_rect[0], o.s_area[0]) || !same_rect(win_rect[1], o.s_area[1]))))
      o.replay_area_ne = true;
    if (color_mask && ((bits ^ o.scope_bits) & (kNdScopeFoveated | kNdScopeWindowed | 0xFF00u)))
      o.replay_fsr_ne = true;
    if (o.replay_note.size() < 200)
      o.replay_note += fmt::format("{}c{}:{:X}@k{}{}/{}{}", o.replay_note.empty() ? "" : ";",
                                   color_mask ? 1 : 0, bits, t.kind, t.dead_skip ? "D" : "",
                                   rect_text(t.left_area), t.kind == 1 ? "/" + rect_text(t.right_area) : "");
  };
  o.scopes = 0;
  o.mask_barriers = 0;
  uint32_t replayed = 0, failed = 0, draws = 0;
  std::vector<const NativeCommand*> run;
  o.cx_skipped = 0;
  // (quest/cxvs/cxvs_q3.inc; gta4_quest_cxvs_oracle 0: cxvs_variant 0, nothing below differs).
  o.cxvs_mode = REXCVAR_GET(gta4_quest_cxvs_oracle);
  o.cxvs_alt[0] = o.cxvs_alt[1] = o.cxvs_alt[2] = o.cxvs_miss = 0;
  const uint8_t cxvs_variant = cxvs_ora::OracleVariant(o.cxvs_mode);
  cxvs_ora_bound_ = cxvs_ora_miss_ = 0;
  for (const NdR3State::Oracle::Entry& e : o.entries) {
    if (!e.recorded || !e.count || e.index >= current_frame_.size()) continue;
    if (e.cx == 3) {  // Negative control: the old path without the cxmark mark (its stencil must then differ)
      ++o.cx_skipped;
      continue;
    }
    NativeRenderingTarget t = e.target;
    if (t.color_attachment_mask) t.color_views[0] = o.hdr_view;
    t.depth_view = o.ds_view;
    const uint32_t mask = t.color_attachment_mask ? 1u : 0u;
    if (open && mask != open_mask) {
      dfn.vkCmdEndRendering(command_buffer);
      open = false;
      // Two dynamic-rendering instances have no implicit dependency: the next scope LOADs what
      // this one STOREd into H' / D' (colour, depth, stencil). An explicit attachment write ->
      // load / read / write barrier, layouts unchanged. Outside a scope the stereo tape repeats a
      // barrier on eye images on their twins: both eyes. Only this oracle replay records it
      // (gta4_quest_nd_r3_oracle 0: never reached).
      NdLaBarrier(dfn, command_buffer, o.hdr, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
      NdLaBarrier(dfn, command_buffer, o.ds, ds_aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kNdLaDepthStages,
                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, kNdLaDepthStages, kNdLaDepthAccess);
      ++o.mask_barriers;
    }
    if (!open) begin(mask);
    const NativeCommand& head = Cmd(e.index);
    const size_t end = std::min(current_frame_.size(), e.index + e.count);
    bool recorded = false;
    // A lamp VS2 / VS5 / VS6 draw: its record below takes the variant pipeline (GetOrCreateDrawPipeline).
    uint32_t cxvs_slot = 0;
    if (cxvs_variant) [[unlikely]] {
      const NativeShader* vs = head.pipeline_state ? head.pipeline_state->vertex_shader_resource : nullptr;
      cxvs_slot = vs ? cxvs_ora::SlotOfHash(vs->hash) : 0u;
    }
    const uint32_t cxvs_bound_before = cxvs_ora_bound_;
    if (cxvs_slot) cxvs_ora_variant_ = cxvs_variant;
    if (head.type == CommandType::kDrawIndexedPrimitive) {
      uint32_t indices = 0;
      for (size_t i = e.index; i < end; ++i) {
        DrawIndexedPrimitiveCommand d{};
        std::memcpy(&d, Cmd(i).bytes.data(),
                    std::min(sizeof(d), Cmd(i).bytes.size()));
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
    cxvs_ora_variant_ = 0;
    if (cxvs_slot) {  // exactly one variant pipeline bound by this record, else a miss
      if (recorded && cxvs_ora_bound_ == cxvs_bound_before + 1) ++o.cxvs_alt[cxvs_slot == 2 ? 0 : cxvs_slot == 5 ? 1 : 2];
      else ++o.cxvs_miss;
    }
    ++replayed;
    draws += e.count;
    if (!recorded) ++failed;
  }
  cxvs_ora_variant_ = 0;
  if (open) dfn.vkCmdEndRendering(command_buffer);
  // --- restore ---
  nd_frame_active_ = saved_frame_active;
  nd_light_frame_ = saved_light;
  nd_census_frame_ = saved_census;
  nd_stats_frame_ = saved_stats;
  nd_r7_draw_ = saved_r7;
  nd_e9_skip_ = saved_e9_skip;
  nd_e9_head_ = saved_e9_head;
  nd_cull_draw_ = saved_cull;
  nd_v2_query_ = saved_v2_query;
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  o.replayed = replayed;
  o.draws = draws;
  if (failed) {
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason=replay-failed draws={}/{} cxvs={} cxvs_miss={}", o.counter,
                      failed, replayed, o.cxvs_mode, o.cxvs_miss));
    o.entries.clear();
    return;  // H' / D' stay in attachment layouts; the next S transitions from UNDEFINED
  }
  // A replay scope the stereo layer did not begin (dead) left H' / D' as seeded or older: the
  // comparison would blame M1 for the reference. S and V are one frame by construction (the
  // latch resets the phase); checked anyway.
  if (o.replay_dead || s.latch_count != o.s_latch) {
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason={} replay_dead={} seed_idle={} gap={} "
                      "sf={} vf={} rscopes={}",
                      o.counter, o.replay_dead ? "replay-dead" : "cross-frame", o.replay_dead,
                      o.seed_idle, o.gap, o.s_frame, o.v_frame, o.replay_note));
    o.entries.clear();
    return;
  }
  // The eye windows of this frame (diff inside / outside).
#if REX_PLATFORM_ANDROID
  float right_offset[4];
  o.win_on = quest_stereo::NdEyeClipInfo(right_offset, o.win[0], o.win[1]);
#else
  o.win_on = false;
#endif
  // --- readback copies per eye: H, H', S, S', Z, Z' ---
  uint32_t eyes = o.eyes;  // as sized at S
  struct EyeImages { VkImage hdr, hdr2, ds, ds2; uint32_t layer[4]; };
  EyeImages images[2]{};
  images[0] = {o.real_hdr->resource.image, o.hdr, o.real_ds->resource.image, o.ds, {0, 0, 0, 0}};
  o.right_note.clear();
  if (eyes & 2u) {
    EyeImages& r = images[1];
    r.hdr = quest_stereo::RightEye(o.real_hdr->resource.image, &r.layer[0]);
    r.hdr2 = quest_stereo::RightEye(o.hdr, &r.layer[1]);
    r.ds = quest_stereo::RightEye(o.real_ds->resource.image, &r.layer[2]);
    r.ds2 = quest_stereo::RightEye(o.ds, &r.layer[3]);
    if (!r.hdr || !r.hdr2 || !r.ds || !r.ds2) {
      eyes &= ~2u;
      o.right_note = fmt::format(" right=unavailable(twins {}{}{}{})", r.hdr ? 1 : 0, r.hdr2 ? 1 : 0,
                                 r.ds ? 1 : 0, r.ds2 ? 1 : 0);
    }
  }
  if (!eyes) {
    NdLog(fmt::format("nd-r3-oracle-skip f={} reason=no-eye{}", o.counter, o.right_note));
    ++o.samples;  // (alternation: the next sample is the left eye)
    o.entries.clear();
    return;
  }
  const NativeImageLayoutSynchronization hdr_sync =
      ImageLayoutSynchronization(o.real_hdr->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization ds_sync = ImageLayoutSynchronization(o.real_ds->layout, ds_aspect);
  // (Barriers on eye images are repeated on their twins by the stereo tape; a readback copy
  // flushes the queued right-eye commands first, so the twins hold the same region.)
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
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    const EyeImages& im = images[eye];
    const auto to_buffer = [&](VkImage image, uint32_t layer, VkImageAspectFlags aspect,
                               uint32_t region) {
      VkBufferImageCopy copy{};
      copy.bufferOffset = o.off[eye][region];
      copy.imageSubresource = {aspect, 0, layer, 1};
      copy.imageExtent = {o.width, o.height, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 o.buffer.buffer, 1, &copy);
    };
    to_buffer(im.hdr, im.layer[0], VK_IMAGE_ASPECT_COLOR_BIT, 0);
    to_buffer(im.hdr2, im.layer[1], VK_IMAGE_ASPECT_COLOR_BIT, 1);
    if (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) {
      to_buffer(im.ds, im.layer[2], VK_IMAGE_ASPECT_STENCIL_BIT, 2);
      to_buffer(im.ds2, im.layer[3], VK_IMAGE_ASPECT_STENCIL_BIT, 3);
    }
    if (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) {
      to_buffer(im.ds, im.layer[2], VK_IMAGE_ASPECT_DEPTH_BIT, 4);
      to_buffer(im.ds2, im.layer[3], VK_IMAGE_ASPECT_DEPTH_BIT, 5);
    }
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
  o.eyes = eyes;
  o.pending = true;
  o.pending_slot = active_frame_slot_ & 1u;
  o.pending_frame = uint32_t(o.counter);
  o.pending_latch = s.latch_count;
  o.entries.clear();
}

// After the slot fence: the comparison (whole image, per eye).
void Gta4NativeGraphicsSystem::NdR3OracleOnSlotCompleted(uint32_t slot) {
  if (!nd_r3_) return;
  NdR3State& s = *nd_r3_;
  NdR3State::Oracle& o = s.oracle;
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
  ++o.samples;
  const uint32_t w = o.width, h = o.height;
  const uint32_t zb = NdLaDepthBytes(o.ds_format);
  const uint8_t* base = o.buffer.mapping;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(o.eyes & (1u << eye))) continue;
    const uint16_t* hn = reinterpret_cast<const uint16_t*>(base + o.off[eye][0]);  // new (visible)
    const uint16_t* ho = reinterpret_cast<const uint16_t*>(base + o.off[eye][1]);  // old (replay)
    const uint8_t* sn = base + o.off[eye][2];
    const uint8_t* so = base + o.off[eye][3];
    const uint8_t* zn = base + o.off[eye][4];
    const uint8_t* zo = base + o.off[eye][5];
    // Eye window in pixels (as stereo_tape EyeWindowRect: outward rounding).
    int32_t wx0 = 0, wy0 = 0, wx1 = int32_t(w), wy1 = int32_t(h);
    if (o.win_on) {
      const float* f = o.win[eye];
      wx0 = std::max(int32_t(std::floor(f[0] * float(w))), 0);
      wy0 = std::max(int32_t(std::floor(f[1] * float(h))), 0);
      wx1 = std::min(int32_t(std::ceil(f[2] * float(w))), int32_t(w));
      wy1 = std::min(int32_t(std::ceil(f[3] * float(h))), int32_t(h));
    }
    uint64_t full = 0, win = 0, rgb = 0, sign0 = 0, alpha = 0, st = 0, dz = 0;
    uint32_t bx0 = w, by0 = h, bx1 = 0, by1 = 0, rgb_max = 0;
    std::string first;
    uint32_t first_count = 0;
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t x = 0; x < w; ++x) {
        const uint64_t p = uint64_t(y) * w + x;
        const uint16_t* a = hn + p * 4;
        const uint16_t* b = ho + p * 4;
        bool d = false, only_sign0 = true, any_rgb = false;
        for (uint32_t c = 0; c < 3; ++c) {
          if (a[c] == b[c]) continue;
          any_rgb = true;
          if (!((a[c] & 0x7FFFu) == 0 && (b[c] & 0x7FFFu) == 0)) only_sign0 = false;
          rgb_max = std::max(rgb_max, ::quest_nd::ndUlp16(a[c], b[c]));
        }
        if (any_rgb) {
          d = true;
          if (only_sign0) ++sign0; else ++rgb;
        }
        if (a[3] != b[3]) { d = true; ++alpha; }
        if (sn[p] != so[p]) { d = true; ++st; }
        if (zb && std::memcmp(zn + p * zb, zo + p * zb, zb) != 0) { d = true; ++dz; }
        if (!d) continue;
        ++full;
        if (int32_t(x) >= wx0 && int32_t(x) < wx1 && int32_t(y) >= wy0 && int32_t(y) < wy1) ++win;
        bx0 = std::min(bx0, x); by0 = std::min(by0, y);
        bx1 = std::max(bx1, x); by1 = std::max(by1, y);
        if (first_count < 12) {
          first += fmt::format("{}{},{}", first_count ? ";" : "", x, y);
          ++first_count;
        }
      }
    }
    // Provenance: what the reference was built from, so a difference explains itself. out_diff
    //   pixels differing OUTSIDE the eye window (windowed frames): neither path draws
    //             there (renderArea and scissors are clamped to the window), so out_diff > 0
    //             means H' / D' did not start equal to H / D -> hint=seed;
    //   win_chg   the eye windows read at S and at V differ (NdEyeClipInfo) -> hint=window;
    //   area_ne   a replay scope got other windows than the block scope at S -> hint=window;
    //   fsr_ne    a colour replay scope's rate-map / window / VRS bits differ from the block
    //             scope's (NdScopeInfo) -> hint=fsr;
    //   seed_idle idle state of H' (1) / D' (2) before this sample's consume texels (the seed
    //             copies and the replay would have been skipped without them); gap = frames since
    //             the left H' / D' were last consumed; sf / vf = submitted frame at S / V;
    //   sfsr      NdScopeInfo bits of the block scope at S (1 rate map, 8 window, VRS << 8),
    //             sarea = its windows (left / right) when windowed; rscopes = per replay scope
    //             c<colour>:<NdScopeInfo bits>@k<kind: 1 eye>[D = dead]/<left area>/<right area>.
    //   hint      - (no difference), seed, window, fsr, or m1 (only inside the window with the
    //             same windows and rate state: suspect M1 itself).
    bool win_chg = o.win_on != o.win_s_on;
    for (uint32_t e = 0; e < 2 && o.win_on && !win_chg; ++e)
      win_chg = !std::equal(o.win[e], o.win[e] + 4, o.win_s[e]);
    const uint64_t out = full - win;
    const char* hint = !full                ? "-"
                       : (o.win_on && out)  ? "seed"
                       : (win_chg || o.replay_area_ne) ? "window"
                       : o.replay_fsr_ne    ? "fsr"
                                            : "m1";
    const auto area = [](const VkRect2D& r) {
      return fmt::format("{},{},{},{}", r.offset.x, r.offset.y, r.offset.x + int32_t(r.extent.width),
                         r.offset.y + int32_t(r.extent.height));
    };
    NdLog(fmt::format(
        "nd-r3-oracle item=M1 n={} f={} eye={} px={} full_diff={} win_diff={} out_diff={} rgb_diff={} "
        "rgb_max={} sign0={} a_diff={} st_diff={} depth_diff={} bbox={} first={} merged={} draws={} "
        "replayed={} scopes={} vrs={} win={} hint={} seed_idle={} gap={} sf={} vf={} win_chg={} "
        "area_ne={} fsr_ne={} sfsr={:X} sarea={} rscopes={} cx_merged={} cx_ctl={} cx_skip={} mbar={} "
        "cxvs={} alt2={} alt5={} alt6={} miss={}{}",
        o.samples, o.pending_frame, eye ? "R" : "L", uint64_t(w) * h, full, win,
        o.win_on ? fmt::format("{}", out) : std::string("-"), rgb, rgb_max, sign0, alpha, st, dz,
        full ? fmt::format("{},{},{},{}", bx0, by0, bx1, by1) : std::string("-"),
        first.empty() ? "-" : first, o.merged, o.draws, o.replayed, o.scopes,
        (o.scope_bits >> 8) & 0xFFu,
        o.win_on ? fmt::format("{},{},{},{}", wx0, wy0, wx1, wy1) : std::string("whole"), hint,
        o.seed_idle, o.gap, o.s_frame, o.v_frame, win_chg ? 1 : 0, o.replay_area_ne ? 1 : 0,
        o.replay_fsr_ne ? 1 : 0, o.scope_bits,
        (o.s_draw_bits & 2u) ? area(o.s_area[0]) + "/" + area(o.s_area[1]) : std::string("-"),
        o.replay_note.empty() ? "-" : o.replay_note, o.cx_merged, o.cx_ctl, o.cx_skipped, o.mask_barriers,
        o.cxvs_mode, o.cxvs_alt[0], o.cxvs_alt[1], o.cxvs_alt[2], o.cxvs_miss, o.right_note));
  }
}

void Gta4NativeGraphicsSystem::NdR3OracleDestroy() {
  if (!nd_r3_) return;
  NdR3State::Oracle& o = nd_r3_->oracle;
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

// Shutdown (next to NdLaOracleRelease): scratch images and the readback buffer.
void Gta4NativeGraphicsSystem::NdR3Release() {
  if (!nd_r3_) return;
  NdR3OracleDestroy();
  if (nd_r3_->oracle.buffer.buffer) DestroyNativeUploadBuffer(nd_r3_->oracle.buffer);
  nd_r3_->oracle.buffer = NativeUploadBuffer{};
  nd_r3_->oracle.pending = false;
}
