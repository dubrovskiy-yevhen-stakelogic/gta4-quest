// ============================================================================
// SH1: the tail of the sun-shadow chain.
// Part of quest/deferred, included by graphics_system.cpp after nd_fog.inc (inside namespace
// rex::graphics::gta4_native); the std-only rules are in nd_sh_tail_rules.h (host test tests/nd_sh_tests.cpp), the SH0
// probes P-S0 / P-S1 / P-S2 / P-S3 / P-S5 in nd_sh_probe.inc (included at the end of this file), the device runs in
// quest/tools/nd/sh_run.sh.
//
// The chain of one frame (flow_a 2-477): the shadow window (first draw into the 1280^2 D32S8 map
// d0 .. the next other draw), R0 = resolve d0 -> texture 13 with the resolve's own d0 clear (flags
// bit 9), SB = shadowsmartblit_vs0 / ps9, one rect-list draw sampling 13 into the R32F alias c14,
// R1 = resolve c14 -> texture 15 (sun ps0, forward, particles sample 15). The adaptive policy (graphics_system.cpp,
// gta4_quest_shadow_update) drops the window on frames without a redraw;
// SB and R1 ran on every frame.
//
// Cvars (hot reload, all 0 by default; off costs one bool test per command):
//   gta4_quest_nd_sh bits      1 SH1(a) T5(b): no redraw -> SB and R1 dropped when provably equal
//                              2 SH1(b) R1 as an image swap (PlanResolveSwap "full overwrite")
//                              4 SH1(c) R0's d0 clear pending until the next touch of d0
//   gta4_quest_nd_sh_probe     SH0 probes (nd_sh_probe.inc): 1 chain (P-S0), 2 census (P-S1),
//                              4 redraw reasons (P-S5), 8 E2/E3/E4 on shadow draws only (P-S2/3)
//   gta4_quest_nd_sh_cap N     P-S2: shadow-window draws capped to N indices (global
//                              gta4_quest_debug_index_cap semantics, shadow draws only; merges of
//                              those draws are off while it is set: 1073741824 = the reference)
//   gta4_quest_sh_tail_oracle N  O-SB: every N-th eligible event is a sample (0 = off)
//   gta4_quest_sh_tail_oracle_mode 1 held (T5(b)) + redraw control, 2 swap (NaN poison)
//   gta4_quest_sh_tail_oracle_neg  1: the sample is a negative control (must be DIFF)
//   gta4_quest_sh1c bits       SH1C: 1 the exact touch relation of the pending
//                              d0 clear (NdShtD0Relate: an address-word / base-word-only match is another image, no
//                              touch; dead only on d0's own handle + descriptor), 2 the counters' negative control
//                              (a full clear of d0 is repaired before it, never dead). 0 = the relation (the next pass's depth clear, another handle with d0's address word, repaired every frame)
//                              Bits 4 / 8 (exact-mode touches): 4 poison (the dropped clear writes 0.5 / 0xA5 into d0:
//                              a reader before the settle sees garbage), 8 the witness's negative control (forced
//                              lookups of d0's image after each drop: blind must count them). With any
//                              bit: the image witness (sh1c blind=[mark,owner]), the resolve-clear of the bound depth /
//                              the depth handoff / the capture are touches, the resolve form is not dropped in the
//                              exact mode (F8), a dead settle needs d0's own image (F5), relation memo (F2)
//
// SH1(a) T5(b) (NdShtAtSb, rules NdShtDecideTail). On a frame whose window is dropped, at SB: SB's
// key (VS / PS hashes, captured constants, recorded fixed state, primitive and count, RT0, the 13
// it samples and its fetch words) equals the last EXECUTED SB's, 13 and 15 are the same images as
// then, nothing but R0 wrote 13 and nothing but SB / R1 touched c14 or wrote 15 since, R1 is not a
// planned swap, and 120 frames passed without such a foreign touch: SB and R1 are not recorded.
// Proof: 15 = SB(13, key); 13 was not written (the window dropped R0, nothing else wrote it), so
// SB would write exactly the bits 15 holds; c14 keeps the same bits too (copy mode: its image
// holds the last SB output) unless another pass wrote c14's handle since (c14_dirty): then c14 is
// HELD and its next observing touch gets 15 -> c14 first (c14 touches no longer refuse; the key is by content,
// NdShtKey; touches of c14's address word on another handle are no touch at all, NdShtC14Relation). Not combined with
// bit 2 on the same frame: PlanResolveSwap exchanges the descriptor slots of R1 BEFORE the decision
// (PrepareFrameTextures runs before
// RecordNativeFrame) and FinalizePlannedResolveSwaps executes a skipped swap anyway, so a planned
// R1 always runs (why=swap-planned; the combination needs the decision hoisted).
//
// SH1(b) (NdShtSwapRule, from PlanResolveSwap's reject(22) "nothing in this frame overwrites the
// surface"): R1 of the remembered chain (same c14, same 15) may swap when every one of the last
// 120 frames began c14's life with an SB satisfying NdShtFullOverwrite (one colour target = c14,
// no depth / stencil test or write, no blend, write mask 0xF, no alpha test / to-mask, full sample
// mask, one rect list of 3 vertices, viewport and scissor covering c14) and nothing touched c14
// after R1. After the swap c14 holds the old 15 (garbage) and SB overwrites all of it before any
// read. The rect's coverage is not visible to the CPU: O-SB mode 2 proves it on samples.
//
// SH1(c) (rules NdShtClearOnTouch): R0 records without its d0 clear (RecordResolveClears reads
// nd_sht_drop_clear_) and the clear stays pending. The headset's form is a separate full depth + stencil kClear of d0
// between R0 and SB (r0_flags 0x14, r0_clear=cmd): it is dropped the same way (its content claim made at once), the
// repair is vkCmdClearDepthStencilImage. The first later RECORDED command touching d0 (depth target or resolve source
// with the same handle / address / EDRAM base + size) settles it:
// a full depth + stencil clear of d0 -> dead (dropped for good); a release of d0 -> forgotten;
// anything else -> the pending clear is recorded right before it (NdShtRepairClear, outside any
// scope), so nothing ever observes d0 without it: exact in every frame, no 120-frame trust needed.
//
// O-SB (NdShtOnSlotCompleted). 15 is captured whole into a host buffer and compared on the
// CPU after the slot fence (mono: both eyes sample the one image 15).
//   mode 1 held:   on a frame bit 1 WOULD skip (bit 1 on or off), the old tail is recorded and 15 is
//                  captured before SB (what the skip leaves) and after R1 (what the old tail
//                  writes): PASS = bit for bit equal. Negative control: 13 cleared to 0.5 before SB
//                  (the old tail now converts other bits) -> must DIFF.
//   mode 1 redraw: the same captures on a redrawn frame (control): with motion the atlas changes
//                  and the capture must see it (`seen`); a static scene gives `same` (no fault).
//   mode 2 swap:   on a frame R1 is a planned swap, c14 is cleared to a NaN before SB; 15 after R1
//                  holds SB's output: PASS = no NaN (every texel overwritten, no read of c14's old
//                  bits). Negative control: c14 cleared to NaN after SB, before R1 -> must DIFF.
//   mode 3 c14: c14 vs 15 bit for bit, at = r1 right after an executed copy R1 (the r1_plain premise of the held c14's
//                  repair) and at = sb on a frame T5(b) skips with a clean c14 (the c14_dirty bookkeeping). Negative
//                  control (at = sb): c14 NaN-poisoned before its capture, the frame then runs the old tail -> must
//                  DIFF.
//   The visible image of a sample frame is the old tail (mode 1) or the poisoned-then-overwritten
//   c14 (mode 2); a negative control shows wrong shadows until the next redraw (<= 100 ms).
//
// Log (logcat GTA4ND):
//   sh-tail frames= skip_frames= held_skipped= samples= swap_planned= swap_fast= swap_copy=
//     swap_refused= clear_dropped= clear_dead= clear_repaired= clear_forgotten= foreign= late=
//     streak_clean= streak_c14= why=<tail reasons> sb=<full-overwrite reasons>   (every 300 frames)
//     + scan_ignored= clear_cmd= c14_holds= c14_dead= keydiff=<key parts that refused> fk=<touch kinds>
//   sh1c bits= mode= frames= deferred= dead= repaired= forgotten= pending= carried= age_max= oldmis= ign=[rel:N]
//     rep=[kind/rel:N] repsum= nogpu= deadimg= rform= blind=[site:N] armed= poison= wneg= calls= memo=
//     (SH1C, same window, while bit 4 / gta4_quest_sh1c / counts); sh1c-repair f= i= type= kind=
//     rel= age= d=... d0=... mode=   (<= 4 / window: the command a pending clear is repaired before);
//     sh1c-blind f= site= i= type= age= mode=   (<= 4 / window: a use of d0's image while its clear is pending)
//   sh-touch f= i= type= kind=w13|w15|c14|alias|addr r1=before|after surf=... c14=...  (P-S0, <= 12 / window)
//   sh-osb n= f= kind= neg= px= diff= nan= first= bbox= max_ulp= verdict= cum=...  (per sample)
//   sh-osb-skip f= reason=

#include "deferred/nd_sh_tail_rules.h"

// gta4_quest_nd_sh is shared with SH3 (quest/deferred/nd_af_shadow.inc, bit 8): whichever file comes
// first defines it (the other one sees the guard).
#ifndef GTA4_QUEST_ND_SH_CVAR_DEFINED
#define GTA4_QUEST_ND_SH_CVAR_DEFINED 1
REXCVAR_DEFINE_UINT32(gta4_quest_nd_sh, 11, "GTA IV/Graphics/Native Renderer",
                      "SH rewrite of the sun shadow pass, bits (0 = "
                      "today's stream): SH1 tail (quest/deferred/nd_sh_tail.inc) 1 frames without a shadow "
                      "redraw drop the smartblit and the 14 -> 15 resolve when 15 provably holds their "
                      "result, 2 the 14 -> 15 resolve as an image swap (full-overwrite rule, 120-frame "
                      "trust), 4 the d0 clear after 0 -> 13 stays pending until the next touch of d0; 8 SH3 "
                      "(quest/deferred/nd_af_shadow.inc)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
#endif
REXCVAR_DEFINE_UINT32(gta4_quest_nd_sh_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "SH0 probes (quest/deferred/nd_sh_probe.inc, logcat GTA4ND sh-*): 1 the "
                      "chain and its states (P-S0), 2 census of the shadow window (P-S1), 4 redraw "
                      "reasons and draws per redraw (P-S5), 8 the E2/E3/E4 probes "
                      "(gta4_quest_nd_geom_probe / _tinycap / _split_probe) on shadow draws only "
                      "(P-S2/P-S3). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_sh_cap, 0, "GTA IV/Graphics/Native Renderer",
                      "SH0 P-S2: shadow-window draws capped to N indices (whole primitives, "
                      "the gta4_quest_debug_index_cap rule, shadow draws only; breaks the image); "
                      "1073741824 = no cap but the same merge-off reference. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_tail_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "SH1 O-SB: every N-th eligible frame texture 15 is captured and compared "
                      "(mode gta4_quest_sh_tail_oracle_mode); logcat GTA4ND sh-osb. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_tail_oracle_mode, 1, "GTA IV/Graphics/Native Renderer",
                      "SH1 O-SB mode: 1 T5(b) held frames (15 before / after the old tail) plus "
                      "redrawn frames as a control; 2 swap (c14 NaN-poisoned before the smartblit, "
                      "no NaN may reach 15); 3 c14 (c14 vs 15 after a copy 14 -> 15, and the clean c14 "
                      "at a T5(b) skip)")
    .range(1, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_tail_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "SH1 O-SB negative control: 1 = mode 1 clears 13 before the smartblit, "
                      "mode 2 poisons c14 after it; every sample must be DIFF (BLIND = the oracle "
                      "cannot see). Shadows are wrong until the next redraw on such a sample")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// SH1C: the touch relation of SH1(c)'s pending d0 clear. Read only while gta4_quest_nd_sh bit 4 is latched or a clear
// is pending (never on the players' path).
REXCVAR_DEFINE_UINT32(gta4_quest_sh1c, 0, "GTA IV/Graphics/Native Renderer",
                      "SH1C (with gta4_quest_nd_sh bit 4): 1 = the exact touch relation of "
                      "the pending d0 clear (the same handle / d0's depth placement key touch; another handle with only "
                      "d0's address word or base word + size does not; dead only on d0's own image), 2 = negative "
                      "control of the counters (a full clear of d0 is repaired before, never dead). 0 = the "
                      "relation (repaired on every frame). 4 = poison (the dropped clear writes 0.5 / 0xA5 into d0), 8 = the "
                      "witness's negative control (forced lookups of d0's image). Line GTA4ND sh1c")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdShtDrop = 1u;     // the command is not recorded
constexpr uint32_t kNdShtOutside = 2u;  // NdShtOutside first, outside any scope
constexpr uint32_t kNdShtM12Unset = 0x100u;
constexpr uint32_t kNdShtLogFrames = 300;
constexpr uint32_t kNdShtPoisonBits = 0x7FC0DEADu;  // a quiet NaN (any NaN counts)
constexpr uint32_t kNdShtCaptureC14 = 2u;  // NdShtCapture15 region flag: capture c14 (R1's source surface), not 15
// Ceiling arm 1 (NdShtArmHeldSeed): f.r0 of a frame whose R0 the title did not capture (a seen, dropped R0
// with no command index; only compared against SIZE_MAX and printed by P-S0).
constexpr size_t kNdShtSeededR0 = SIZE_MAX - 1;

struct NdShtSurf {
  uint32_t handle = 0, address = 0, base = 0, width = 0, height = 0, format = 0;
  bool valid() const { return handle != 0; }
};
template <typename D>
NdShtSurf NdShtSurfOf(const D& d) {
  return {d.handle, d.address, d.base, d.width, d.height, d.format};
}
template <typename D>
bool NdShtSameMem(const D& d, const NdShtSurf& s) {
  return s.handle && d.handle && (d.handle == s.handle || (d.address && d.address == s.address));
}
// the renderer's placement key (surface_view.h GetGuestPlacementKey: EDRAM base tiles = address & 0x7FF, sample
// pitch, sample width / height -- the MSAA scale applied -- and depth). Another handle with an equal key
// materializes from the key's owner image, resolves from it and resolve-clears it (FindPlacementOwner in
// PrepareSurfaceContent / RecordResolve / RecordResolveClears). The key does NOT need an equal `base` word: a 2x
// 1280x640 view and a 1x 1280x1280 one at the same tile share it. Undecodable views with the same base tiles
// count as equal (conservative).
template <typename A, typename B>
bool NdShtSameKey(const A& a, const B& b, bool depth) {
  if (!a.handle || !b.handle || ((a.address ^ b.address) & 0x7FFu)) return false;
  SurfaceDescriptor da{}, db{};
  da.handle = a.handle, da.base = a.base, da.address = a.address, da.width = a.width, da.height = a.height;
  db.handle = b.handle, db.base = b.base, db.address = b.address, db.width = b.width, db.height = b.height;
  GuestSurfaceView va{}, vb{};
  const bool oa = DecodeGuestSurfaceView(da, depth, va), ob = DecodeGuestSurfaceView(db, depth, vb);
  return !oa || !ob || GetGuestPlacementKey(va) == GetGuestPlacementKey(vb);
}
// d0 aliasing, conservative: the same memory, the same EDRAM base word and size, or d0's placement key (a depth
// resolve / resolve-clear of another handle with d0's key reads / writes d0's image).
template <typename D>
bool NdShtDepthAlias(const D& d, const NdShtSurf& s) {
  return NdShtSameMem(d, s) ||
         (s.handle && d.handle && d.base == s.base && d.width == s.width && d.height == s.height) ||
         NdShtSameKey(d, s, true);
}
// c14 aliasing: a colour surface with c14's EDRAM base and size has c14's placement key candidates
// (GuestPlacementKey: base tiles, pitch, sample size), so it may materialize from c14's placement
// owner -- a read of c14's bits through another handle. Conservative superset.
template <typename D>
bool NdShtEdramAlias(const D& d, const NdShtSurf& s) {
  return s.handle && d.handle && d.base == s.base && d.width == s.width && d.height == s.height;
}
inline bool NdShtIsDraw(CommandType t) {
  return t == CommandType::kDrawPrimitive || t == CommandType::kDrawPrimitiveUp ||
         t == CommandType::kDrawIndexedPrimitive;
}
// graphics_system.cpp shadow_map_targets (the sun shadow map: no colour, square depth >= 512).
template <typename D>
bool NdShtShadowTargets(const D& color0, const D& depth) {
  return color0.width == 0 && depth.handle && depth.width >= 512 && depth.width == depth.height;
}
// Guest primitive type and vertex / index count of a draw command.
inline void NdShtDrawArgs(const NativeCommandBytes& bytes, CommandType type, uint32_t& prim,
                         uint32_t& count) {
  prim = count = 0;
  if (type == CommandType::kDrawIndexedPrimitive && bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand d{};
    std::memcpy(&d, bytes.data(), sizeof(d));
    prim = d.primitive_type;
    count = d.index_count;
  } else if (type == CommandType::kDrawPrimitive && bytes.size() >= sizeof(DrawPrimitiveCommand)) {
    DrawPrimitiveCommand d{};
    std::memcpy(&d, bytes.data(), sizeof(d));
    prim = d.primitive_type;
    count = d.vertex_count;
  } else if (type == CommandType::kDrawPrimitiveUp && bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
    DrawPrimitiveUpCommand d{};
    std::memcpy(&d, bytes.data(), sizeof(d));
    prim = d.primitive_type;
    count = d.vertex_count;
  }
}
// Redraw reasons (P-S5): bit 0 adaptive off, 1 no map, 2 moved, 3 turned, 4 sun, 5 age.
inline uint32_t NdShtM12Why(bool adaptive_off, bool no_map, bool moved, bool turned, bool sun, bool age) {
  return (adaptive_off ? 1u : 0u) | (no_map ? 2u : 0u) | (moved ? 4u : 0u) | (turned ? 8u : 0u) |
         (sun ? 16u : 0u) | (age ? 32u : 0u);
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdShtState {
  bool active = false;  // observed the last frame (a gap forgets every streak)
  // Latched per frame (NdShtFrameBegin).
  uint32_t bits = 0, probe = 0, cap = 0, oracle = 0, oracle_mode = 1, neg = 0;
  uint32_t submitted = 0;
  bool skip_frame = false, shadows_off = false, diagnostic = false;
  uint64_t frames = 0;
  uint32_t saved_cap = 0;
  bool cap_set = false;
  uint32_t m12_why = kNdShtM12Unset;
  // This frame's chain.
  struct Frame {
    bool window = false;
    size_t window_first = SIZE_MAX;
    uint32_t draws = 0;
    uint64_t indices = 0;
    NdShtSurf d0, c14;
    SurfaceDescriptor c14_desc{};  // (the chain's SB RT0: NdShtC14Relation needs the whole descriptor)
    uint64_t writes_foreign = 0;   // foreign writes of 13 / 15 this frame (the T5(b) streak)
    size_t r0 = SIZE_MAX, sb = SIZE_MAX, r1 = SIZE_MAX, r1_peek = SIZE_MAX, r1_drop = SIZE_MAX;
    bool sb_checked = false;
    uint64_t t13_gen = 0, t15_gen = 0;
    uint32_t r0_flags = 0;
    bool r0_recorded = false, r0_clear_flag = false, r0_clear_dropped = false;
    bool clear_cmd_after_r0 = false;  // P-S0: a kClear of d0 between R0 and SB
    bool leading_clear_seen = false, leading_clear_full = false;
    NdShtSbWhy sb_why = NdShtSbWhy::kNotDraw;
    NdShtTailWhy tail = NdShtTailWhy::kNoChain;
    bool chain = false, sb_dropped = false, sb_executed = false, r1_executed = false;
    bool r1_swap_planned = false;
    uint64_t sb_key = 0;
    NdShtKey sb_parts;
    uint64_t sb_vs = 0, sb_ps = 0;
    uint32_t sb_prim = 0, sb_count = 0, sb_wm = 0;
    VkImage t13_image = VK_NULL_HANDLE;
    bool c14_touched = false, c14_first_ok = true, c14_after_r1 = false;
    uint64_t foreign = 0;
    bool r1_check = false;
    VkImage c14_image_before = VK_NULL_HANDLE;
    SurfaceDescriptor r1_source{};
    bool r1_content_ready = false;  // the planned swap takes PlanResolveSwap's content_ready path (no copy)
    bool r1_clears = false;         // R1 clears c14 after the copy (flag 0x100): c14 then holds the clear colour
    // O-SB mode 3 (kC14): at = sb (the clean c14 at a T5(b) skip) or at = r1 (c14 vs 15 after a copy R1)
    bool osb_c14_at_sb = false;
    // quest/nfg/n3_sh.inc; all false / 0 while gta4_quest_n3 is 0: A2's night seed and facts, the O-SB kNight
    // captures around R0, the A0 identity capture after R1, the A0 night-shape probe.
    bool n3_on = false, n3_probe = false, n3_night = false, n3_seeded = false, n3_r0_held = false;
    // Split (quest/m53/m53_split_rec.inc): R0 of a capture / abort frame not recorded (a T5(b) hold frame for SB /
    // R1, as n3_r0_held); m53_out: NdShtOutside runs the split's copy (1 snapshot, 2 restore)
    bool m53_r0_held = false;
    uint8_t m53_out = 0;
    bool n3_d0_touch = false, n3_clear_seen = false, n3_clear_full = true, n3_ref_ok = false;
    bool n3_cap_before_r0 = false, n3_cap_after_r0 = false, n3_ident_after_r1 = false, n3_neg = false;
    bool n3_r1_night_seen = false, n3_r1_night_swap = false, n3_r0_like = false;
    uint8_t n3_why = 0xFF;
    uint32_t n3_clears = 0, n3_r0_like_flags = 0, n3_t15_readers = 0;
    uint64_t n3_clear_hash = 0, n3_key = 0, n3_t15_ps = 0;
    SurfaceDescriptor n3_clear_desc{};  // the leading clear's depth_stencil (R0 must read this image: handle + descriptor)
    // Ceiling arm 1 (NdShtArmHeldSeed): a held arm frame; the seed waits for SB / fired.
    bool m28_armed = false, m28_seed = false, m28_seeded = false;
    bool repair = false;
    bool sh1c_poison = false;       // SH1C bit 4: poison d0 outside (the drop command)
    bool repair_c14 = false;        // the swapped-out c14 gets 15's bits back before this command
    bool poisoned_after_sb = false; // O-SB mode 2 negative control: 15 is not SB(13) after this R1
    // O-SB.
    bool osb = false, osb_neg = false, osb_before_sb = false, osb_before_r1 = false,
         osb_after_r1 = false, osb_a = false;
    NdShtOsbKind osb_kind = NdShtOsbKind::kHeld;
    uint64_t osb_t15_gen = 0;
  } f;
  // The last executed SB + R1 (T5(b)).
  bool have_last = false;
  uint64_t last_key = 0, last_t13_gen = 0, last_t15_gen = 0;
  NdShtKey last_parts;  // (which part of the key changed -- sh-tail keydiff=[...])
  VkImage last_t13_image = VK_NULL_HANDLE, last_t15_image = VK_NULL_HANDLE;
  uint64_t writes13_since = 0, writes15_since = 0;
  // T-hold O-HOLD (quest/m28/m28_thold.inc): the same writes, never reset (13: a recorded R0 or a foreign write; 15:
  // foreign writes only -- the chain's own R1 rewrites 15 = SB(13) on every frame that runs the tail)
  uint64_t t13_writes = 0, t15_foreign = 0;
  // c14's image may hold something other than the last executed SB's output: a draw / clear into c14's handle, a
  // resolve from it that clears or swaps it, its release. A clean c14 needs no hold at a skip (its image still
  // holds SB(13) = 15's bits); a dirty one is held (15 -> c14 at its next observing touch).
  bool c14_dirty = true;
  VkImage last_c14_image = VK_NULL_HANDLE;
  bool last_sb_ok = false;  // the last seen SB satisfied NdShtFullOverwrite
  // quest/nfg/n3_sh.inc: the last RECORDED R0 when it was a constant-eligible night R0 (a full leading clear of d0
  // with these values, no draw / other write into d0 before it, no R0 clear flag), with 13's write count right after
  // it and 13's image: a later night R0 with equal facts writes the bits 13 still holds.
  struct N3NightRef {
    bool valid = false;
    uint64_t clear_hash = 0, key = 0, t13_writes = 0, t13_gen = 0;
    VkImage t13_image = VK_NULL_HANDLE;
  } n3_ref;
  uint8_t n3_last_why = 0xFF;  // the previous night frame's quest_n3::N3NightWhy (0xFF: none; N3PredictNightHold)
  // The chain remembered from earlier frames (the planner runs before this frame's loop).
  NdShtSurf rem_c14, rem_d0;
  SurfaceDescriptor rem_c14_desc{};
  uint64_t rem_t13_gen = 0, rem_t15_gen = 0;
  uint32_t rem_r0_flags = 0;  // (ceiling arm 1: NdShtArmHeldSeed; P-S0 prints it)
  NdShtStreak clean, c14_first;
  // P-S0: PlanResolveSwap's verdict on R1 this frame (reason, UINT32_MAX = planned / not seen). Only R1 itself
  // (source c14's handle, destination 15); other resolves matching c14's handle OR address go to other_rejects
  // (the old r1_reject was the LAST such resolve's reason: r22 while R1 itself got r3).
  uint32_t r1_reject = UINT32_MAX;
  std::array<uint64_t, 24> r1_rejects{}, other_rejects{};
  uint32_t touch_logged = 0;  // sh-touch lines in this log window (P-S0)
  // SH1(b) exact: after an executed swap of R1 the c14 surface holds 15's OLD image while the texture 15
  // holds the bits the old path leaves in c14 (SB's output). Until an executed full-overwrite SB
  // rewrites c14, any other touch of c14 (or a write of 15) first copies 15 -> c14: no frame ever
  // observes the swapped-out bits, so the 120-frame trust is no longer what makes the swap exact.
  NdShtStaleC14 c14;  // nd_sh_tail_rules.h NdShtStaleOnTouch
  NdShtSurf stale_c14;
  SurfaceDescriptor stale_c14_desc{};
  uint64_t stale_t15_gen = 0;
  VkImage stale_t15_image = VK_NULL_HANDLE, stale_c14_image = VK_NULL_HANDLE;
  // SH1(c).
  NdShtPendingClear pc;
  std::optional<NativeCommand> pc_command;
  ResolveCommand pc_resolve{};
  NdShtSurf pc_d0;
  bool pc_stencil = true;
  // the form the headset has (r0_clear=cmd): a separate full kClear of d0 between R0 and SB is the one kept
  // pending; its repair is vkCmdClearDepthStencilImage with the clear's values (NdShtRepairClear).
  bool pc_cmd = false;
  ClearCommand pc_clear{};
  SurfaceDescriptor pc_d0_desc{};
  // SH1C: gta4_quest_sh1c latched per frame (0 unless bit 4 / a pending clear), the frame of the drop (age / carried),
  // the settling touch's kind and relation for the counters (set right before NdShtTouchD0).
  uint32_t sh1c = 0;
  uint64_t pc_frame = 0;
  NdShtD0Kind tk_kind = NdShtD0Kind::kR0;
  NdShtD0Rel tk_rel = NdShtD0Rel::kNone;
  size_t tk_index = 0;
  uint32_t tk_type = 0;
  SurfaceDescriptor tk_desc{};
  uint32_t sh1c_logged = 0;  // sh1c-repair lines in this log window (<= 4)
  // F1 witness: d0's image at the kClear-form drop (pointer + lifetime id; armed into nd_sh1c_watch_ while the clear
  // is pending and gta4_quest_sh1c != 0), SH1C's own lookups (not blind), the bit-8 forced reads still due, the last
  // hooked command (blind lines). F2: a two-entry memo of the relation per descriptor (exact mode; reset at every
  // drop).
  const NativeSurfaceImage* sh1c_img = nullptr;
  uint64_t sh1c_img_id = 0;
  bool sh1c_self = false;
  bool sh1c_neg_due = false;
  size_t cur_index = 0;
  uint32_t cur_type = 0;
  uint32_t sh1c_blind_logged = 0;
  struct Sh1cMemo {
    SurfaceDescriptor d{};
    bool valid = false, depth_view = true, old = false;
    NdShtD0Rel rel = NdShtD0Rel::kNone;
  };
  std::array<Sh1cMemo, 2> sh1c_memo{};
  uint32_t sh1c_memo_next = 0;
  // O-SB.
  NativeUploadBuffer readback{};
  bool readback_coherent = true, readback_failed = false;
  uint64_t osb_counter = 0, osb_ctl_counter = 0, osb_samples = 0;
  bool osb_pending = false;
  uint32_t osb_slot = 0, osb_w = 0, osb_h = 0;
  uint64_t osb_frame = 0, osb_latch = 0;
  NdShtOsbKind osb_kind = NdShtOsbKind::kHeld;
  bool osb_neg = false, osb_at_sb = false;
  VkDeviceSize osb_region = 0;
  uint64_t cum_pass = 0, cum_diff = 0, cum_seen = 0, cum_same = 0, cum_neg_ok = 0, cum_blind = 0,
           cum_invalid = 0;
  // Counters of the log window.
  struct Win {
    uint64_t frames = 0, skip_frames = 0, held_skipped = 0, samples = 0;
    uint64_t swap_planned = 0, swap_fast = 0, swap_copy = 0, swap_refused = 0;
    uint64_t clear_dropped = 0, clear_dead = 0, clear_repaired = 0, clear_forgotten = 0;
    uint64_t foreign = 0, late = 0, alias = 0;
    uint64_t c14_repaired = 0, c14_lost = 0, c14_forgotten = 0;
    uint64_t c14_holds = 0, c14_dead = 0, scan_ignored = 0, clear_cmd = 0;
    std::array<uint64_t, size_t(NdShtTailWhy::kCount)> tail{};
    std::array<uint64_t, size_t(NdShtSbWhy::kCount)> sb{};
    std::array<uint64_t, size_t(NdShtKeyPart::kCount)> keydiff{};  // held frames refused by `key`, per part
    std::array<uint64_t, size_t(NdShtFk::kCount)> fk{};
    // SH1C: touches the old relation takes that the exact one ignores (per relation), repairs per kind x relation,
    // settles in a later frame than the drop, the largest age (frames), facts-builder self-check (old != relation).
    std::array<uint64_t, size_t(NdShtD0Rel::kCount)> sh1c_ign{};
    std::array<uint64_t, size_t(NdShtD0Kind::kCount) * size_t(NdShtD0Rel::kCount)> sh1c_rep{};
    uint64_t sh1c_carried = 0, sh1c_age_max = 0, sh1c_oldmis = 0;
    // F1 blind uses of d0's image per site, frames armed, poison writes, forced reads (bit 8); F7 repairs decided but
    // not written (no image / failed record); F5 dead settles refused for another image; F8 resolve forms not dropped
    // in the exact mode; F2 relation evaluations and memo hits.
    std::array<uint64_t, size_t(NdSh1cSite::kCount)> sh1c_blind{};
    uint64_t sh1c_armed = 0, sh1c_poison = 0, sh1c_wneg = 0, sh1c_nogpu = 0, sh1c_deadimg = 0, sh1c_rform = 0;
    uint64_t sh1c_calls = 0, sh1c_memo_hits = 0;
  } win;
  // ---- SH0 probes (nd_sh_probe.inc) ----
  uint32_t chain_logged_frames = 0;
  uint64_t chain_signature = 0;
  struct Census {  // P-S1, per redraw frame and over the window
    uint64_t frames = 0, draws = 0, indices = 0, quads = 0, groups = 0, occluders = 0, segments = 0;
    uint64_t ps_draws = 0, vs0 = 0, vs1 = 0, bias = 0, clamp = 0, clip = 0, alpha = 0, a2c = 0;
    uint64_t indexed = 0, up = 0, nonindexed = 0, stencil_test = 0;
    std::array<uint64_t, 8> cull{};
    std::array<uint64_t, 8> depth_func{};
    uint32_t draws_min = UINT32_MAX, draws_max = 0;
    std::unordered_map<uint64_t, uint64_t> families;  // NdShtMix(vs, ps) -> draws
    std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> family_names;  // -> (vs, ps)
  } census;
  struct CensusFrame {
    bool in_quads = false;
    uint64_t prev_core = 0;
    uint32_t group_draws = 0, group_segments = 0;
    std::vector<uint32_t> groups;  // draws per group
    std::vector<std::string> quad_lines;
    uint32_t draws = 0;
  } cf;
  bool census_detail_logged = false;
  struct Redraw {  // P-S5
    uint64_t frames = 0, redraws = 0, night = 0, unset = 0;
    std::array<uint64_t, 6> why{};
    uint64_t n_sum = 0;
    uint32_t n_min = UINT32_MAX, n_max = 0;
    std::array<uint32_t, 4> contexts{};
  } redraw;
};

// ---------------------------------------------------------------- frame --
// RecordNativeFrame, right after the decision (skip_shadows / shadows_off of this frame).
void Gta4NativeGraphicsSystem::NdShtFrameBegin(uint32_t submitted_frame, bool skip_shadows,
                                              bool shadows_off, bool diagnostic) {
  NdCshFrame(skip_shadows, shadows_off, diagnostic);  // P-C1 (nd_sh_probe.inc; off: one cvar read)
  const uint32_t bits = REXCVAR_GET(gta4_quest_nd_sh) & kNdShtKnown;
  const uint32_t probe = REXCVAR_GET(gta4_quest_nd_sh_probe) & kNdShtProbeKnown;
  const uint32_t cap = REXCVAR_GET(gta4_quest_nd_sh_cap);
  const uint32_t oracle = REXCVAR_GET(gta4_quest_sh_tail_oracle);
  const uint32_t m12_why = nd_sht_m12_why_;
  nd_sht_m12_why_ = kNdShtM12Unset;
  nd_sht_drop_clear_ = nullptr;
  // A pending d0 clear and a swapped-out c14 are honoured even when every switch is off.
  const bool pending = nd_sht_ && (nd_sht_->pc.pending || nd_sht_->c14.stale);
  if (!bits && !probe && !cap && !oracle && !pending) [[likely]] {
    nd_sht_frame_ = nd_sht_probe_on_ = nd_sht_probe_scope_ = false;
    if (nd_sht_ && nd_sht_->active) {
      // Frames go unobserved from here: nothing remembered may be trusted when it comes back on.
      NdShtState& s = *nd_sht_;
      s.active = false;
      s.have_last = false;
      s.clean = NdShtStreak{};
      s.c14_first = NdShtStreak{};
      s.rem_c14 = s.rem_d0 = NdShtSurf{};
      s.rem_c14_desc = SurfaceDescriptor{};
      s.c14_dirty = true;
      s.rem_t13_gen = s.rem_t15_gen = 0;
      s.n3_ref = NdShtState::N3NightRef{};  // (N3 A2: no night reference across unobserved frames)
      s.n3_last_why = 0xFF;
    }
    return;
  }
  if (!nd_sht_) nd_sht_ = std::make_shared<NdShtState>();
  NdShtState& s = *nd_sht_;
  s.active = true;
  s.bits = bits;
  s.probe = probe;
  s.cap = cap;
  s.oracle = oracle;
  s.oracle_mode = std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_sh_tail_oracle_mode), 1, 3);
  s.neg = REXCVAR_GET(gta4_quest_sh_tail_oracle_neg) ? 1u : 0u;
  s.submitted = submitted_frame;
  s.skip_frame = skip_shadows;
  s.shadows_off = shadows_off;
  s.diagnostic = diagnostic;
  s.m12_why = m12_why;
  // SH1C: the relation switch, only while SH1(c) can act (bit 4, or a clear still pending after it went off)
  s.sh1c = ((bits & kNdShtDeadClear) || s.pc.pending) ? (REXCVAR_GET(gta4_quest_sh1c) & kNdSh1cKnown) : 0u;
  // (SH1C F1: the witness follows a live switch of gta4_quest_sh1c while a kClear-form clear is pending)
  if (s.pc.pending && s.sh1c_img) nd_sh1c_watch_ = s.sh1c ? s.sh1c_img : nullptr;
  if (nd_sh1c_watch_) ++s.win.sh1c_armed;
  s.saved_cap = g_quest_debug_draw.index_cap;
  s.cap_set = false;
  s.f = NdShtState::Frame{};
  s.cf = NdShtState::CensusFrame{};
  // (r1_reject is NOT reset here: PlanResolveSwap ran in PrepareFrameTextures, before this; NdShtEndFrame resets it)
  ++s.frames;
  if (s.osb_pending && s.frames - s.osb_latch > 8) {  // the slot never completed (unsubmitted)
    s.osb_pending = false;
    NdLog(fmt::format("sh-osb-skip f={} reason=lost", s.osb_frame));
  }
  nd_sht_frame_ = true;
  nd_sht_probe_on_ = (probe & kNdShtProbeRedraw) != 0;
  nd_sht_probe_scope_ = (probe & kNdShtProbeScope) != 0;
  if (n3_) [[unlikely]] N3ShFrameBegin();  // quest/nfg/n3_sh.inc: A2 / A0 of this frame
}

// CPU ceiling arm 1 (quest/m28/m28_ceiling.inc, gta4_quest_m28_title_shskip; measurement only), RecordNativeFrame
// right after NdShtFrameBegin on a frame the title held: the title did not capture the window's draws, clears and R0,
// so without a seed the frame's chain would start at SB with no window and no R0: NdShtAtSb (T5(b)) runs only after a
// seen R0, SB would be an ordinary draw touching c14 (c14_first breaks: bit 2 never plans R1 as a swap) and R1 a
// foreign write of 15 (the clean streak breaks) -- SB and R1 recorded on every held frame, which base drops. The base
// stream of such a frame has the window and R0 right before SB, dropped by the skip. The seed is armed here and fires
// in NdShtAtCommand at the first draw with SB's signature (it samples the remembered 13 into the remembered c14; not
// at the frame start: the draws before the shadow pass would be taken for SB): the window and R0 count as seen and
// dropped right before it (the remembered chain's d0, 13 and R0 flags), so SB and R1 meet the same rules as in base.
// T5(b)'s proof holds as in base: R0 really did not run (13 untouched since the last executed SB); a 13 that changed
// meanwhile (a new generation) matches no draw and the tail runs as an ordinary draw + resolve (seed_miss). No chain
// remembered yet: nothing armed (seed_miss).
void Gta4NativeGraphicsSystem::NdShtArmHeldSeed() {
  NdShtState& s = *nd_sht_;
  s.f.m28_armed = true;
  s.f.m28_seed = s.rem_d0.valid() && s.rem_c14.valid() && s.rem_t13_gen != 0;
}

// A touch of d0 while its clear is pending (SH1(c)).
// SH1C: the caller set s.tk_* (kind, relation, command) first; the settle is counted by kind x relation.
uint32_t Gta4NativeGraphicsSystem::NdShtTouchD0(uint8_t touch) {
  NdShtState& s = *nd_sht_;
  const bool was = s.pc.pending;
  const NdShtClearAct a = NdShtClearOnTouch(s.pc, NdShtTouch(touch));
  if (was && a != NdShtClearAct::kNone) {  // (SH1C counters)
    // (the settling command's own uses of d0's image are not blind -- it is recorded after this hook)
    nd_sh1c_watch_ = nullptr;
    s.sh1c_neg_due = false;
    const uint64_t age = s.frames >= s.pc_frame ? s.frames - s.pc_frame : 0;
    if (age) ++s.win.sh1c_carried;
    s.win.sh1c_age_max = std::max(s.win.sh1c_age_max, age);
    if (a == NdShtClearAct::kRepair) {
      const size_t k = std::min<size_t>(size_t(s.tk_kind), size_t(NdShtD0Kind::kCount) - 1);
      const size_t r = std::min<size_t>(size_t(s.tk_rel), size_t(NdShtD0Rel::kCount) - 1);
      ++s.win.sh1c_rep[k * size_t(NdShtD0Rel::kCount) + r];
      if (s.sh1c_logged < 4) {
        ++s.sh1c_logged;
        const SurfaceDescriptor& d = s.tk_desc;
        NdLog(fmt::format("sh1c-repair f={} i={} type={} kind={} rel={} age={} d={:08X}/{:08X} base={:X} {}x{} "
                          "d0={:08X}/{:08X} base={:X} {}x{} mode=0x{:X}",
                          s.frames, s.tk_index, s.tk_type, NdShtD0KindName(s.tk_kind), NdShtD0RelName(s.tk_rel), age,
                          d.handle, d.address, d.base, d.width, d.height, s.pc_d0.handle, s.pc_d0.address,
                          s.pc_d0.base, s.pc_d0.width, s.pc_d0.height, s.sh1c));
      }
    }
  }
  switch (a) {
    case NdShtClearAct::kDead: ++s.win.clear_dead; s.pc_command.reset(); s.pc_cmd = false; return 0;
    case NdShtClearAct::kForget: ++s.win.clear_forgotten; s.pc_command.reset(); s.pc_cmd = false; return 0;
    case NdShtClearAct::kRepair: s.f.repair = true; return kNdShtOutside;
    default: return 0;
  }
}

// a use of the watched image (MarkNativeSurfaceImageUsed / FindPlacementOwner; nd_sh1c_watch_ is armed only while a
// kClear-form clear is pending with gta4_quest_sh1c != 0, so the players' path never gets here). Not the settling
// command's (NdShtTouchD0 disarms before it records), not SH1C's own lookups (sh1c_self).
void Gta4NativeGraphicsSystem::NdSh1cWitnessHit(const NativeSurfaceImage& image, uint8_t site) const {
  NdShtState* sp = nd_sht_.get();
  if (!sp || !sp->pc.pending || sp->sh1c_img != &image) {
    nd_sh1c_watch_ = nullptr;  // (a stale arm)
    return;
  }
  NdShtState& s = *sp;
  if (s.sh1c_self || image.lifetime_id != s.sh1c_img_id) return;  // (own lookup / a recycled address)
  ++s.win.sh1c_blind[std::min<size_t>(site, size_t(NdSh1cSite::kCount) - 1)];
  if (s.sh1c_blind_logged < 4) {
    ++s.sh1c_blind_logged;
    NdLog(fmt::format("sh1c-blind f={} site={} i={} type={} age={} d0={:08X}/{:08X} mode=0x{:X}", s.frames,
                      NdSh1cSiteName(NdSh1cSite(site)), s.cur_index, s.cur_type,
                      s.frames >= s.pc_frame ? s.frames - s.pc_frame : 0, s.pc_d0.handle, s.pc_d0.address, s.sh1c));
  }
}

// bit 4: the dropped kClear-form clear writes 0.5 / 0xA5 into d0 instead of nothing (outside any scope, right after the
// drop). Every later reader of d0 before the settle would see it; the settle (the next leading clear = dead, or a
// repair) overwrites it.
void Gta4NativeGraphicsSystem::NdSh1cPoison(VkCommandBuffer command_buffer) {
  NdShtState& s = *nd_sht_;
  s.sh1c_self = true;
  NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(s.pc_d0_desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  s.sh1c_self = false;
  if (!d0 || d0 != s.sh1c_img || !d0->resource.image || !(d0->aspect & VK_IMAGE_ASPECT_DEPTH_BIT)) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageAspectFlags aspect =
      VK_IMAGE_ASPECT_DEPTH_BIT | (s.pc_stencil ? (d0->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
  const VkImageLayout from = d0->layout;
  const VkImageLayout back = from == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : from;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(from, d0->aspect);
  const NativeImageLayoutSynchronization after = ImageLayoutSynchronization(back, d0->aspect);
  NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearDepthStencilValue value{0.5f, 0xA5u};
  const VkImageSubresourceRange range{aspect, 0, 1, 0, 1};
  dfn.vkCmdClearDepthStencilImage(command_buffer, d0->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1,
                                  &range);
  NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, back,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              after.stages | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                  VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              after.access | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                  VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
  d0->layout = back;
  ++s.win.sh1c_poison;
}

// SH1C: how a surface relates to the pending clear's d0 (nd_sh_tail_rules.h NdShtD0Relate). depth_view: the surface is
// a depth target / a depth resolve source (a colour resolve source cannot reach a depth placement owner).
uint8_t Gta4NativeGraphicsSystem::NdShtD0Relation(const SurfaceDescriptor& d, bool depth_view) const {
  const NdShtState& s = *nd_sht_;
  const NdShtSurf& d0 = s.pc_d0;
  NdShtD0Facts x;
  x.valid = d.handle && d0.handle;
  if (!x.valid) return uint8_t(NdShtD0Rel::kNone);
  x.same_handle = d.handle == d0.handle;
  x.same_desc = SurfaceDescriptorsEqual(d, s.pc_d0_desc);
  x.depth_view = depth_view;
  x.same_tiles = !((d.address ^ d0.address) & 0x7FFu);
  if (x.same_tiles) {
    // (NdShtSameKey's decode: both read as depth, the fields DecodeGuestSurfaceView reads)
    SurfaceDescriptor da{}, db{};
    da.handle = d.handle, da.base = d.base, da.address = d.address, da.width = d.width, da.height = d.height;
    db.handle = d0.handle, db.base = d0.base, db.address = d0.address, db.width = d0.width, db.height = d0.height;
    GuestSurfaceView va{}, vb{};
    const bool oa = DecodeGuestSurfaceView(da, true, va), ob = DecodeGuestSurfaceView(db, true, vb);
    x.decodable = oa && ob;
    x.key_equal = x.decodable && GetGuestPlacementKey(va) == GetGuestPlacementKey(vb);
  }
  x.same_address = d.address && d.address == d0.address;
  x.same_base_size = d.base == d0.base && d.width == d0.width && d.height == d0.height;
  return uint8_t(NdShtD0Relate(x));
}

// A touch of 13 / c14 / 15 by anything but the chain (R0 writing 13, SB writing c14, R1), kind NdShtFk.
// Only writes of 13 / 15 refuse T5(b); c14 touches are settled by the held / swapped-out c14 rule
// (NdShtStaleOnTouch) and feed the bit-2 streak; `addr` (c14's address word on another handle) is counted only.
void Gta4NativeGraphicsSystem::NdShtForeign(uint8_t kind, size_t index, const NativeCommand& command,
                                           const SurfaceDescriptor* d) {
  NdShtState& s = *nd_sht_;
  const NdShtFk k = NdShtFk(kind);
  ++s.win.fk[size_t(k) < s.win.fk.size() ? size_t(k) : 0];
  if (k != NdShtFk::kAddr) {
    ++s.f.foreign;
    ++s.win.foreign;
  }
  if (k == NdShtFk::kW13 || k == NdShtFk::kW15) {
    ++s.f.writes_foreign;
    if (k == NdShtFk::kW13) {
      ++s.writes13_since;
      ++s.t13_writes;  // (T-hold O-HOLD)
    } else {
      ++s.writes15_since;
      ++s.t15_foreign;
    }
    if (s.f.sb_dropped) ++s.win.late;  // decided before this write (logged: the 120-frame trust failed)
  }
  // P-S0: what touches c14's memory (foreign=4 per frame, unexplained by the log).
  if ((s.probe & kNdShtProbeChain) && s.touch_logged < 12) {
    ++s.touch_logged;
    NdLog(fmt::format("sh-touch f={} i={} type={} kind={} r1={} {}", s.frames, index, uint32_t(command.type),
                      NdShtFkName(k), s.f.r1 == SIZE_MAX ? "before" : "after",
                      d ? fmt::format("surf={:08X}/{:08X} base={:X} {}x{} gfmt={:X} c14={:08X}/{:08X} base={:X} {}x{}",
                                      d->handle, d->address, d->base, d->width, d->height, d->format,
                                      s.rem_c14_desc.handle, s.rem_c14_desc.address, s.rem_c14_desc.base,
                                      s.rem_c14_desc.width, s.rem_c14_desc.height)
                        : std::string("tex")));
  }
}

// How a colour surface (or a colour resolve source) relates to c14 (NdShtRel). Surface images are keyed by
// handle (GetOrCreateSurfaceImage: surface_images_by_handle_), and another surface reads c14's bits only by
// materializing from c14 as the placement owner of an EQUAL GuestPlacementKey (FindPlacementOwner is exact).
// So: the same handle = the same image; another handle with c14's key = alias (conservative: an undecodable
// view counts as alias); another handle with only c14's `address` word = no data path (PlanResolveSwap's
// same_memory counts it: 2 resolves + 2 draws per frame after R1).
uint8_t Gta4NativeGraphicsSystem::NdShtC14Relation(const SurfaceDescriptor& d, const SurfaceDescriptor& c14,
                                                  bool colour) const {
  if (!d.handle || !c14.handle) return uint8_t(NdShtRel::kNone);
  // (the key is compared whenever the EDRAM base tiles match, not only for an equal `base` word -- the key
  // scales pitch / size by the MSAA mode, so another `base` can share it; comparing `base` called such a
  // surface `addr` = no touch, and NdShtScanIgnores let PlanResolveSwap pass it)
  const bool same_key = colour && d.handle != c14.handle && NdShtSameKey(d, c14, false);
  return uint8_t(NdShtRelate(d.handle == c14.handle, same_key, d.address && d.address == c14.address));
}

// The record loop, every command (inside the shadow-window block, before its drops). Returns
// kNdShtDrop / kNdShtOutside.
uint32_t Gta4NativeGraphicsSystem::NdShtAtCommand(const NativeCommand& command, size_t index,
                                                 bool draw, bool shadow_window, bool skip_shadows) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  uint32_t act = 0;
  nd_sht_drop_clear_ = nullptr;
  s.cur_index = index;  // (SH1C witness lines)
  s.cur_type = uint32_t(command.type);
  // bit 8 (the witness's negative control, never in price runs): at the first command after a drop, one lookup of d0's
  // image through another handle with d0's placement key (FindPlacementOwner = the kKey path) and one by d0's own
  // descriptor (GetOrCreateSurfaceImage cache hit = MarkNativeSurfaceImageUsed): blind must count both.
  if (s.sh1c_neg_due && s.pc.pending) [[unlikely]] {
    s.sh1c_neg_due = false;
    SurfaceDescriptor alias = s.pc_d0_desc;
    alias.handle ^= 0x00100000u;
    (void)FindPlacementOwner(alias, true);
    (void)GetOrCreateSurfaceImage(s.pc_d0_desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    s.win.sh1c_wneg += 2;
  }
  if (f.r1 != SIZE_MAX && index > f.r1) {
    if (f.r1_check) NdShtAfterR1();
    if (f.osb_after_r1 && command.type != CommandType::kRenderPhaseMarker) act |= kNdShtOutside;
    // 13 and 15 captured right after an executed R1 (quest/nfg/n3_sh.inc)
    if (f.n3_ident_after_r1 && command.type != CommandType::kRenderPhaseMarker) act |= kNdShtOutside;
  }
  // O-SB kNight: 13 captured right after the sampled night R0
  if (f.n3_cap_after_r0 && f.r0 < kNdShtSeededR0 && index > f.r0 && command.type != CommandType::kRenderPhaseMarker)
    act |= kNdShtOutside;
  const NativePipelineState* state = command.pipeline_state.get();
  const bool window_draw = draw && shadow_window;
  // A touch of c14 by anything but the chain's SB / R1 (colour targets, colour resolve sources): the same
  // handle (the same image) or c14's placement key (alias). Another handle with only c14's address word is
  // no touch (NdShtC14Relation). A held / swapped-out c14 gets 15's bits back first, unless the touch is a
  // clear of all of c14's colour (full_clear: then the held bits are dead).
  const auto c14_touch = [&](const SurfaceDescriptor& d, bool colour, bool full_clear, bool writes) {
    // (cheap prefilter: nothing shares c14's handle or EDRAM base tiles on most commands; the base tiles --
    // address & 0x7FF -- are part of the placement key, the `base` word is not a superset of it)
    const SurfaceDescriptor& c14 = f.c14.valid() ? f.c14_desc : s.rem_c14_desc;
    const bool near_c14 =
        c14.handle && d.handle && (d.handle == c14.handle || !((d.address ^ c14.address) & 0x7FFu));
    const bool near_stale = s.c14.stale && d.handle &&
                            (d.handle == s.stale_c14_desc.handle || !((d.address ^ s.stale_c14_desc.address) & 0x7FFu));
    if (!near_c14 && !near_stale) [[likely]] return false;
    bool stale = false;
    if (near_stale) {
      const NdShtRel rel = NdShtRel(NdShtC14Relation(d, s.stale_c14_desc, colour));
      if (rel == NdShtRel::kSame || rel == NdShtRel::kAlias) {
        stale = true;
        switch (NdShtStaleOnTouch(s.c14, full_clear && rel == NdShtRel::kSame ? NdShtC14Touch::kFullClear
                                                                             : NdShtC14Touch::kOther)) {
          case NdShtC14Act::kRepair:
            f.repair_c14 = true;
            act |= kNdShtOutside;
            // (repaired before this command: c14 = 15's bits again; this command's own write re-dirties it below)
            s.c14_dirty = false;
            s.last_c14_image = s.stale_c14_image;
            break;
          case NdShtC14Act::kDead: ++s.win.c14_dead; break;
          default: break;
        }
        if (writes) s.c14_dirty = true;  // (even when c14's descriptor changed since the hold)
      }
    }
    const NdShtRel rel = near_c14 ? NdShtRel(NdShtC14Relation(d, c14, colour)) : NdShtRel::kNone;
    if (rel == NdShtRel::kAddrOnly) NdShtForeign(uint8_t(NdShtFk::kAddr), index, command, &d);
    if (rel != NdShtRel::kSame && rel != NdShtRel::kAlias) return stale;
    NdShtForeign(uint8_t(rel == NdShtRel::kSame ? NdShtFk::kC14 : NdShtFk::kAlias), index, command, &d);
    if (rel == NdShtRel::kAlias) ++s.win.alias;
    // (an alias writes c14's IMAGE too -- a resolve-clear / swap of another handle with c14's key clears /
    // exchanges the key's owner image, RecordResolveClears' FindPlacementOwner; c14 must not stay "clean" then)
    if (writes) s.c14_dirty = true;
    if (f.r1 != SIZE_MAX) f.c14_after_r1 = true;
    if (!f.c14_touched) f.c14_first_ok = full_clear && rel == NdShtRel::kSame;
    f.c14_touched = true;
    return true;
  };
  // SH1C: a command touching the surface `d` while SH1(c)'s d0 clear is pending (callers test s.pc.pending). The
  // relation (NdShtDepthAlias) decides unless gta4_quest_sh1c bit 1 (NdShtD0IsTouch);
  // clear_full: -1 not a clear, 0 a clear that is not a full depth + stencil rect of d0, 1 a full one (dead only on
  // d0's own image: NdShtD0ClearTouch). Touches the old relation takes and the exact one does not are counted (ign).
  // In the exact mode the clear stays pending over whole frames (every draw checks it), so the relation is memoized
  // per descriptor (two entries, reset at every drop; the key is every field the facts and NdShtDepthAlias
  // read: SurfaceDescriptorsEqual + the whole address word + the view). An exact dead settle also needs the clear's
  // image to be d0's dropped-from image.
  const auto d0_touch = [&](const SurfaceDescriptor& d, bool depth_view, NdShtD0Kind kind, int clear_full) -> uint32_t {
    const bool exact = (s.sh1c & kNdSh1cExact) != 0;
    ++s.win.sh1c_calls;
    bool old = false;
    NdShtD0Rel rel = NdShtD0Rel::kNone;
    const NdShtState::Sh1cMemo* hit = nullptr;
    if (exact) {
      for (const NdShtState::Sh1cMemo& m : s.sh1c_memo)
        if (m.valid && m.depth_view == depth_view && m.d.address == d.address && SurfaceDescriptorsEqual(m.d, d)) {
          hit = &m;
          break;
        }
    }
    if (hit) {
      ++s.win.sh1c_memo_hits;
      old = hit->old;
      rel = hit->rel;
    } else {
      old = NdShtDepthAlias(d, s.pc_d0);
      rel = NdShtD0Rel(NdShtD0Relation(d, depth_view));
      if (NdShtD0Old(rel) != old) ++s.win.sh1c_oldmis;  // (self-check of the facts builder: must stay 0)
      if (exact) {
        NdShtState::Sh1cMemo& m = s.sh1c_memo[s.sh1c_memo_next];
        s.sh1c_memo_next = (s.sh1c_memo_next + 1) % uint32_t(s.sh1c_memo.size());
        m.d = d, m.valid = true, m.depth_view = depth_view, m.old = old, m.rel = rel;
      }
    }
    if (!(exact ? NdShtD0IsTouch(rel) : old)) {
      if (old) ++s.win.sh1c_ign[size_t(rel)];
      return 0;
    }
    s.tk_kind = kind;
    s.tk_rel = rel;
    s.tk_index = index;
    s.tk_type = uint32_t(command.type);
    s.tk_desc = d;
    NdShtTouch t = clear_full < 0 ? NdShtTouch::kOther
                                  : NdShtD0ClearTouch(rel, clear_full == 1, exact, (s.sh1c & kNdSh1cSentinel) != 0);
    if (exact && t == NdShtTouch::kFullClearDS) {
      // (the clear's image as ResolveRenderingTarget gets it: a 1x guest depth takes no scene sample override)
      s.sh1c_self = true;
      const NativeSurfaceImage* ci = GetOrCreateSurfaceImage(d, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
      s.sh1c_self = false;
      const bool same_image = ci && s.sh1c_img && ci == s.sh1c_img && ci->lifetime_id == s.sh1c_img_id &&
                              d.sample_type == uint32_t(xenos::MsaaSamples::k1X);
      t = NdShtD0DeadImage(t, exact, same_image);
      if (t != NdShtTouch::kFullClearDS) ++s.win.sh1c_deadimg;
    }
    return NdShtTouchD0(uint8_t(t));
  };
  // P-S2: the shadow-only cap (the recorder's global debug cap, swapped around window draws).
  if (s.cap) {
    const bool want = window_draw && !skip_shadows && !s.shadows_off;
    if (want != s.cap_set) {
      g_quest_debug_draw.index_cap = want ? s.cap : s.saved_cap;
      s.cap_set = want;
    }
  }
  if (window_draw) {
    if (!f.window) {
      f.window = true;
      f.window_first = index;
      if (state) f.d0 = NdShtSurfOf(state->depth_stencil);
      // Split (quest/m53/m53_split_rec.inc; off: one bool): a dynamic frame restores the static layer into d0 before
      // this first window draw (outside any scope; refused: the frame becomes an abort)
      if (m53s_on_ && !skip_shadows && !s.shadows_off) [[unlikely]] {
        if (M53SplitAtWindow(command, f.leading_clear_seen && f.leading_clear_full)) {
          f.m53_out = 2;
          act |= kNdShtOutside;
        }
      }
    }
    ++f.draws;
    if (!skip_shadows && !s.shadows_off) {  // (recorded: neither the skip nor the night drop)
      if (s.probe & kNdShtProbeCensus) NdShtCensusDraw(command);
      if (s.pc.pending && state) act |= d0_touch(state->depth_stencil, true, NdShtD0Kind::kWin, -1);
    }
    return act;
  }
  switch (command.type) {
    case CommandType::kResolve: {
      if (command.bytes.size() < sizeof(ResolveCommand)) break;
      ResolveCommand r;
      std::memcpy(&r, command.bytes.data(), sizeof(r));
      const uint64_t dest = command.resolve_destination ? command.resolve_destination->generation : 0;
      const bool dropped = skip_shadows && shadow_window;  // the window drops its resolves
      // quest/nfg/n3_sh.inc: A2's night seed (R0 of a night frame has no window: the title drew no caster), the A0
      // night-shape probe, d0 writes before R0 (off: one bool test)
      if (f.n3_on) [[unlikely]] N3ShAtResolve(command, dest);
      // Split (quest/m53/m53_split_rec.inc; off: one bool): R0 of a split title frame with no window draw in this part
      // (an empty caster list, or the window in an earlier part) is recognised as N3 A2's night seed does it -- the
      // remembered d0 -> the remembered 13 -- so a capture / abort drops it and a dynamic frame restores
      if (m53s_on_ && !f.window && f.r0 == SIZE_MAX && (r.flags & 7u) == 4u && s.rem_d0.valid() &&
          r.source.handle == s.rem_d0.handle && NdShtSameMem(r.source, s.rem_d0) && dest && dest == s.rem_t13_gen)
          [[unlikely]] {
        f.window = true;
        f.d0 = s.rem_d0;
      }
      if (f.window && f.r0 == SIZE_MAX && (r.flags & 7u) == 4u && NdShtSameMem(r.source, f.d0)) {
        // R0: d0 -> 13.
        f.r0 = index;
        f.t13_gen = dest;
        f.r0_flags = r.flags;
        f.r0_recorded = !dropped;
        f.r0_clear_flag = (r.flags & (1u << 9)) != 0;
        // A provably constant night R0 is not recorded (no content claim, 13's generation unchanged); an O-SB
        // kNight sample records it with 13 captured around it
        if (f.n3_seeded) [[unlikely]] {
          const uint32_t n3a = N3ShAtR0(command);
          if (n3a & kNdShtDrop) {
            f.r0_recorded = false;
            return act | kNdShtDrop;
          }
          act |= n3a;
        }
        // Split (quest/m53/m53_split_rec.inc; off: one bool): a capture frame snapshots d0 and drops R0, an abort (or
        // an unrestored dynamic frame) drops R0; texture 13 / 15 keep the previous complete atlas
        if (m53s_on_ && f.r0_recorded) [[unlikely]] {
          const uint32_t m53a = M53SplitAtR0(command);
          if (m53a & 1u) f.m53_out = 1;
          if (m53a & 4u) {  // a window-less dynamic frame: S -> d0 right before R0, R0 recorded
            f.m53_out = 2;
            act |= kNdShtOutside;
          }
          if (m53a & 2u) {
            f.r0_recorded = false;
            f.m53_r0_held = true;
            // SH1C (gta4_quest_sh1c != 0): a capture snapshots d0 (M53SplitOutside, after the repair in
            // NdShtOutside) -- a touch of a still pending clear, as the R0 it replaces would be
            if (s.pc.pending && s.sh1c && f.m53_out == 1) {
              s.tk_kind = NdShtD0Kind::kM53;
              s.tk_rel = NdShtD0Rel(NdShtD0Relation(r.source, true));
              s.tk_index = index;
              s.tk_type = uint32_t(command.type);
              s.tk_desc = r.source;
              act |= NdShtTouchD0(uint8_t(NdShtTouch::kOther));
            }
            return act | (f.m53_out ? kNdShtOutside : 0u) | kNdShtDrop;
          }
        }
        if (!f.r0_recorded) break;
        ++s.writes13_since;  // 13 rewritten: only a recognized SB + R1 after it re-arms T5(b)
        ++s.t13_writes;      // (T-hold O-HOLD)
        if (n3_) [[unlikely]] N3ShR0Recorded(command);  // (N3 A2: the night reference, or none)
        if (s.pc.pending) {
          // (no recorded touch since the last drop: the old path cleared d0 right before this)
          s.tk_kind = NdShtD0Kind::kR0;  // (SH1C counters: R0 reads d0 whatever the relation)
          s.tk_rel = NdShtD0Rel(NdShtD0Relation(r.source, true));
          s.tk_index = index;
          s.tk_type = uint32_t(command.type);
          s.tk_desc = r.source;
          act |= NdShtTouchD0(uint8_t(NdShtTouch::kOther));
          break;
        }
        // (the exact mode keeps only the kClear form pending -- the resolve form would carry QuestMakeRefsOwning
        // references over the held frames and repair through a later frame's placement owners)
        if ((s.bits & kNdShtDeadClear) && f.r0_clear_flag && !s.diagnostic && state && state->depth_stencil.handle &&
            (s.sh1c & kNdSh1cExact)) {
          ++s.win.sh1c_rform;
          break;
        }
        if ((s.bits & kNdShtDeadClear) && f.r0_clear_flag && !s.diagnostic && state &&
            state->depth_stencil.handle) {
          s.pc_cmd = false;
          s.pc_command.emplace(command);
          if (s.pc_command->QuestMakeRefsOwning() != 0) {
            s.pc_command.reset();
            break;
          }
          s.pc_resolve = r;
          s.pc_resolve.flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type) & ~(1u << 8);
          s.pc_d0 = NdShtSurfOf(state->depth_stencil);
          s.pc_d0_desc = state->depth_stencil;  // (SH1C: the relation's descriptor; RepairClear reads it only with pc_cmd)
          s.pc_frame = s.frames;
          s.sh1c_memo = {};  // (SH1C F2: the memo belongs to this d0)
          s.sh1c_img = nullptr;  // (SH1C F1: no witness / dead-image check on the resolve form; refused in exact, F8)
          NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(state->depth_stencil, true,
                                                           VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
          s.pc_stencil = !d0 || (d0->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
          s.pc.Drop();
          nd_sht_drop_clear_ = &command;
          f.r0_clear_dropped = true;
          ++s.win.clear_dropped;
        }
        break;
      }
      if (f.sb != SIZE_MAX && f.r1 == SIZE_MAX && f.c14.valid() && r.source.handle == f.c14.handle) {
        // R1: c14 -> 15.
        f.r1 = index;
        f.t15_gen = dest;
        f.r1_source = r.source;
        f.r1_clears = (NormalizeResolveSampleFlags(r.flags, r.source.sample_type) & (1u << 8)) != 0;
        f.r1_swap_planned = command.resolve_swap != UINT32_MAX;
        if (f.r1_swap_planned && command.resolve_swap < planned_resolve_swaps_.size()) {
          // RecordResolve's content_ready (the swap needs no copy): swap_fast vs swap_copy in the log.
          const PlannedResolveSwap& plan = planned_resolve_swaps_[command.resolve_swap];
          if (plan.surface) {
            const NativeSurfaceImage& surface = *plan.surface;
            const NativePlacementOwner* owner = FindPlacementOwner(r.source, false);
            const NativeSurfaceImage* source =
                GetOrCreateSurfaceImage(r.source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
            f.r1_content_ready = (owner ? owner->image == &surface : source == &surface) && surface.ever_written &&
                                 surface.aspect_content.Has(VK_IMAGE_ASPECT_COLOR_BIT);
          }
        }
        if (index == f.r1_drop) {
          act |= kNdShtDrop;
          break;
        }
        f.r1_executed = true;
        f.r1_check = true;
        if (f.n3_probe) [[unlikely]] N3ShAtR1();  // An identity sample after this R1?
        if (NativeSurfaceImage* c14 = GetOrCreateSurfaceImage(r.source, false,
                                                              VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false))
          f.c14_image_before = c14->resource.image;
        if (f.osb_before_r1) act |= kNdShtOutside;
        break;
      }
      // Anything else: foreign writes of 13 / 15, reads of c14, reads of d0.
      if (dest && (dest == f.t13_gen || dest == s.rem_t13_gen)) NdShtForeign(uint8_t(NdShtFk::kW13), index, command, nullptr);
      else if (dest && (dest == f.t15_gen || dest == s.rem_t15_gen)) NdShtForeign(uint8_t(NdShtFk::kW15), index, command, nullptr);
      if (s.c14.stale && dest && dest == s.stale_t15_gen &&  // 15 still holds the swapped-out / held c14's bits
          NdShtStaleOnTouch(s.c14, NdShtC14Touch::kWrite15) == NdShtC14Act::kRepair) {
        f.repair_c14 = true;
        act |= kNdShtOutside;
      }
      // (a depth resolve's source is a depth surface; a resolve writes its source when it clears it after the
      // copy, flag 0x100, or when it is planned as an image swap)
      c14_touch(r.source, (r.flags & 7u) != 4u, false,
                ((r.flags | NormalizeResolveSampleFlags(r.flags, r.source.sample_type)) & (1u << 8)) != 0 ||
                    command.resolve_swap != UINT32_MAX);
      if (s.pc.pending && !dropped) act |= d0_touch(r.source, (r.flags & 7u) == 4u, NdShtD0Kind::kResolve, -1);
      // SH1C (gta4_quest_sh1c != 0): flags bit 9 makes RecordResolveClears clear the BOUND depth
      // (pipeline_state->depth_stencil), not the source -- a write of d0's image when it is bound
      if (s.pc.pending && s.sh1c && !dropped && (r.flags & (1u << 9)) && state)
        act |= d0_touch(state->depth_stencil, true, NdShtD0Kind::kRClear, 0);
      break;
    }
    case CommandType::kClear: {
      if (!state) break;
      // The window drops clears inside it, and on skipped frames every clear of the map.
      const bool dropped =
          skip_shadows && (shadow_window || NdShtShadowTargets(command.snapshot_render_targets[0],
                                                              command.snapshot_depth_stencil));
      ClearCommand c{};
      if (command.bytes.size() >= sizeof(c)) std::memcpy(&c, command.bytes.data(), sizeof(c));
      if (!f.window && NdShtShadowTargets(state->render_targets[0], state->depth_stencil)) {
        f.leading_clear_seen = true;  // P-S0: the clear that opens the window
        f.leading_clear_full = NdShtFullDepthStencilClear(c.flags, c.left, c.top, c.right, c.bottom,
                                                         state->depth_stencil.width,
                                                         state->depth_stencil.height, true);
      }
      if (f.r0 != SIZE_MAX && f.sb == SIZE_MAX && NdShtSameMem(state->depth_stencil, f.d0))
        f.clear_cmd_after_r0 = true;
      // The night frame's clears of d0 before R0 (values, fullness) (off: one bool)
      if (f.n3_on) [[unlikely]] N3ShAtClear(command, c, dropped);
      if (dropped) break;
      if (s.pc.pending) {
        // (full = the same handle and a full D+S rect of d0's size; SH1C: NdShtD0ClearTouch adds the handle /
        // descriptor rule to this rect test)
        const bool full_rect = NdShtFullDepthStencilClear(c.flags, c.left, c.top, c.right, c.bottom, s.pc_d0.width,
                                                          s.pc_d0.height, s.pc_stencil);
        act |= d0_touch(state->depth_stencil, true, NdShtD0Kind::kClear, full_rect ? 1 : 0);
      }
      // SH1(c), the kClear form (r0_flags=0x14 without the resolve's clear bit, r0_clear=cmd): a full depth +
      // stencil clear of d0 between R0 and SB, no colour, is dropped and kept pending exactly like the flag
      // form. The CPU bookkeeping of the clear (d0's content claim) happens now, as the old path's would; only
      // the GPU write waits for the next recorded touch of d0 (normally the next redraw's leading full
      // clear: dead).
      // (not while an earlier pending clear's repair is queued for this command -- NdShtOutside runs after
      // this returns and would record the NEW pending values instead of the old surface's clear)
      if ((s.bits & kNdShtDeadClear) && !s.diagnostic && f.r0 != SIZE_MAX && f.r0_recorded && f.sb == SIZE_MAX &&
          !s.pc.pending && !f.repair && !(c.flags & 0xFu) && command.bytes.size() >= sizeof(c) && state->depth_stencil.handle &&
          state->depth_stencil.handle == f.d0.handle && state->depth_stencil.address == f.d0.address) {
        NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(state->depth_stencil, true,
                                                         VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
        const bool stencil = d0 && (d0->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
        if (d0 && d0->resource.image &&
            NdShtFullDepthStencilClear(c.flags, c.left, c.top, c.right, c.bottom, state->depth_stencil.width,
                                       state->depth_stencil.height, stencil)) {
          s.pc_command.reset();
          s.pc_cmd = true;
          s.pc_clear = c;
          s.pc_d0 = NdShtSurfOf(state->depth_stencil);
          s.pc_d0_desc = state->depth_stencil;
          s.pc_frame = s.frames;  // (SH1C: age / carried)
          s.pc_stencil = stencil;
          ClaimSurfaceContent(*d0, state->depth_stencil, true, s.submitted, command.render_phase,
                              NativePlacementOwner::WriteKind::kExplicitClear,
                              VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u));
          s.pc.Drop();
          f.r0_clear_dropped = true;
          ++s.win.clear_dropped;
          ++s.win.clear_cmd;
          // d0's image (F5 dead check, F1 witness armed with gta4_quest_sh1c != 0), the memo reset (F2), bit 4
          // poison outside right now, bit 8 forced reads at the next command
          s.sh1c_memo = {};
          s.sh1c_img = d0;
          s.sh1c_img_id = d0->lifetime_id;
          if (s.sh1c) {
            nd_sh1c_watch_ = d0;
            if (s.sh1c & kNdSh1cPoison) {
              f.sh1c_poison = true;
              act |= kNdShtOutside;
            }
            s.sh1c_neg_due = (s.sh1c & kNdSh1cWitnessNeg) != 0;
          }
          return act | kNdShtDrop;
        }
      }
      for (uint32_t slot = 0; slot < kRenderTargetCount; ++slot) {
        const SurfaceDescriptor& rt = state->render_targets[slot];
        const bool full = (c.flags & (1u << slot)) && c.left <= 0 && c.top <= 0 &&
                          c.right >= int32_t(rt.width) && c.bottom >= int32_t(rt.height);
        // (any binding as a target may write c14's image: the clear itself, or a materialization into it)
        if (c14_touch(rt, true, full, true)) break;
      }
      break;
    }
    case CommandType::kDepthSurfaceHandoff: {
      // SH1C (gta4_quest_sh1c != 0): the explicit depth handoff reads its source and writes its destination
      // (RecordDepthSurfaceHandoff) -- either may be d0's image
      if (!s.pc.pending || !s.sh1c || command.bytes.size() < sizeof(DepthSurfaceHandoffCommand)) break;
      DepthSurfaceHandoffCommand handoff{};
      std::memcpy(&handoff, command.bytes.data(), sizeof(handoff));
      act |= d0_touch(handoff.source, true, NdShtD0Kind::kHandoff, -1);
      if (s.pc.pending) act |= d0_touch(handoff.destination, true, NdShtD0Kind::kHandoff, -1);
      break;
    }
    case CommandType::kReleaseResource: {
      if ((!s.pc.pending && !s.c14.stale && !s.rem_c14.valid() && !f.n3_on) ||
          command.bytes.size() < sizeof(ReleaseResourceCommand))
        break;
      ReleaseResourceCommand release{};
      std::memcpy(&release, command.bytes.data(), sizeof(release));
      // A release of d0 before the night R0 is a touch; of 13, the end of the night reference
      if (f.n3_on) [[unlikely]] N3ShAtRelease(command, release.resource);
      if (s.pc.pending && release.resource == s.pc_d0.handle) {
        s.tk_kind = NdShtD0Kind::kRelease;  // (SH1C counters)
        s.tk_rel = NdShtD0Rel::kSame;
        s.tk_index = index;
        s.tk_type = uint32_t(command.type);
        s.tk_desc = s.pc_d0_desc;
        act |= NdShtTouchD0(uint8_t(NdShtTouch::kRelease));
      }
      if (release.resource && release.resource == s.rem_c14.handle) s.c14_dirty = true;  // (a new image: undefined)
      if (s.c14.stale && release.resource == s.stale_c14.handle &&  // the content dies with the surface
          NdShtStaleOnTouch(s.c14, NdShtC14Touch::kRelease) == NdShtC14Act::kForget)
        ++s.win.c14_forgotten;
      break;
    }
    default: {
      if (!draw || !state) break;
      // A draw into d0 before the night R0, the night's readers of 15 (off: one bool)
      if (f.n3_on) [[unlikely]] N3ShAtDraw(command);
      // Ceiling arm 1 (NdShtArmHeldSeed): SB of a held arm frame -- the draw sampling the remembered 13 into the
      // remembered c14 -- finds the window and R0 seen and dropped right before it, as in base.
      if (f.m28_seed && f.r0 == SIZE_MAX) [[unlikely]] {
        bool samples13 = false;
        for (uint32_t t = 0; t < kTextureStageCount && !samples13; ++t)
          samples13 = command.textures[t] && command.textures[t]->generation == s.rem_t13_gen;
        if (samples13 && state->render_targets[0].handle == s.rem_c14.handle) {
          f.m28_seed = false;
          f.m28_seeded = true;
          f.window = true;
          f.d0 = s.rem_d0;
          f.r0 = kNdShtSeededR0;
          f.t13_gen = s.rem_t13_gen;
          f.r0_flags = s.rem_r0_flags;
          f.r0_recorded = false;
          f.r0_clear_flag = (s.rem_r0_flags & (1u << 9)) != 0;
        }
      }
      if (f.r0 != SIZE_MAX && !f.sb_checked) {
        f.sb_checked = true;
        act |= NdShtAtSb(command, index, skip_shadows);
        if (act & kNdShtDrop) break;
        if (f.chain) {
          // The chain's SB: its c14 write is the chain's own (NdShtAtSb). An SB that neither tests nor
          // writes depth / stencil leaves a d0 bound to it unobserved and unchanged; any other SB is a d0
          // touch (a depth WRITE too: census #106 has depth=1/7/1, and a later repair would wipe it).
          const NativeFixedFunctionState& x = command.fixed_function_state;
          const bool uses_ds = (x.depth_enable && (x.depth_function != 7 || x.depth_write_enable)) || x.stencil_enable;
          if (uses_ds && s.pc.pending) act |= d0_touch(state->depth_stencil, true, NdShtD0Kind::kSb, -1);
          break;
        }
        // (not the smartblit -- an ordinary draw for the c14 / d0 checks below)
      }
      for (const SurfaceDescriptor& rt : state->render_targets)
        if (c14_touch(rt, true, false, true)) break;
      if (s.pc.pending) act |= d0_touch(state->depth_stencil, true, NdShtD0Kind::kDraw, -1);
      break;
    }
  }
  return act;
}

// The first draw after R0 (SB when the chain is the one of flow_a).
uint32_t Gta4NativeGraphicsSystem::NdShtAtSb(const NativeCommand& command, size_t index,
                                            bool skip_shadows) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  const NativePipelineState& st = *command.pipeline_state;
  const NativeFixedFunctionState& x = command.fixed_function_state;
  uint32_t act = 0;
  f.sb = index;
  // (c14 is this draw's RT0 only when it is the chain's SB; a different first draw after R0 must not
  // replace the remembered c14 for the frame's touch checks)
  const NdShtSurf c14 = NdShtSurfOf(st.render_targets[0]);
  // R1: the next resolve of c14, no draw or clear in between.
  for (size_t j = index + 1; j < current_frame_.size() && j < index + 9; ++j) {
    const NativeCommand& next = View(j);
    if (next.type == CommandType::kResolve && next.bytes.size() >= sizeof(ResolveCommand)) {
      ResolveCommand r;
      std::memcpy(&r, next.bytes.data(), sizeof(r));
      if (c14.handle && r.source.handle == c14.handle) f.r1_peek = j;  // (the same handle = the same image)
      break;
    }
    if (NdShtIsDraw(next.type) || next.type == CommandType::kClear) break;
  }
  const NativeCommand* r1 = f.r1_peek != SIZE_MAX ? &Cmd(f.r1_peek) : nullptr;
  bool samples13 = false;
  uint32_t stage13 = 0;
  for (uint32_t t = 0; t < kTextureStageCount && !samples13; ++t) {
    if (command.textures[t] && command.textures[t]->generation == f.t13_gen) {
      samples13 = true;
      stage13 = t;
    }
  }
  f.chain = r1 && samples13 && f.t13_gen;
  f.c14 = f.chain ? c14 : NdShtSurf{};
  f.c14_desc = f.chain ? st.render_targets[0] : SurfaceDescriptor{};
  // Full-overwrite facts.
  NdShtSbFacts facts;
  facts.draw = true;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i)
    if (st.render_targets[i].handle) facts.color_mask |= 1u << i;
  facts.rt0_is_c14 = r1 != nullptr;
  facts.depth_target = st.depth_stencil.handle != 0;
  facts.depth_test = x.depth_enable && x.depth_function != 7;
  facts.depth_write = x.depth_enable && x.depth_write_enable;
  facts.stencil = x.stencil_enable != 0;
  facts.blend_rt0 = NativeBlendEnableMask(x.blend_controls, 1u) != 0;
  facts.write_mask_rt0 = x.color_write_mask & 0xFu;
  facts.alpha_test = x.alpha_test_enable != 0;
  facts.alpha_to_mask = x.alpha_to_mask_enable != 0;
  facts.sample_mask = x.sample_mask;
  NdShtDrawArgs(command.bytes, command.type, facts.prim, facts.vertex_count);
  facts.vp_x = std::bit_cast<float>(x.viewport_bits[0]);
  facts.vp_y = std::bit_cast<float>(x.viewport_bits[1]);
  facts.vp_w = std::bit_cast<float>(x.viewport_bits[2]);
  facts.vp_h = std::bit_cast<float>(x.viewport_bits[3]);
  facts.width = st.render_targets[0].width;
  facts.height = st.render_targets[0].height;
  facts.scissor_enable = x.scissor_enable != 0;
  for (int i = 0; i < 4; ++i) facts.scissor[i] = x.scissor[i];
  f.sb_why = NdShtFullOverwrite(facts);
  ++s.win.sb[size_t(f.sb_why)];
  if (f.chain) s.last_sb_ok = f.sb_why == NdShtSbWhy::kOk;  // (the planner trusts the chain's SB only)
  const NativeShader* vs = st.vertex_shader_resource;
  const NativeShader* ps = st.pixel_shader_resource;
  f.sb_vs = vs ? vs->hash : 0;
  f.sb_ps = ps ? ps->hash : 0;
  f.sb_prim = facts.prim;
  f.sb_count = facts.vertex_count;
  f.sb_wm = facts.write_mask_rt0;
  // The key: everything SB's output depends on besides 13's content, by CONTENT (the old key mixed
  // vertex_constants_hash / pixel_constants_hash -- the identity of the whole bank version, an address for a
  // lazily hashed one -- and captured_* whole-bank hashes: a new value every frame, why=key on 196/300 held
  // frames). A part that cannot be read takes a nonce (never equal: no skip).
  const uint64_t nonce = NdShtMix(0xBADull, s.frames);
  NdShtKey parts;
  parts[NdShtKeyPart::kShaders] = NdShtMix(f.sb_vs, f.sb_ps);
  // The constants SB's shaders read: the bank's upload prefix (NativeConstantUploadPrefix, what the recorder
  // uploads for this draw), from the materialized version (the bytes the recorder uploads from).
  const auto bank = [&](const std::shared_ptr<const ConstantStateVersion>& version, const NativeShader* shader,
                        size_t bank_size) -> uint64_t {
    if (!version) return nonce;
    const std::vector<uint8_t>* bytes = AuthoritativeConstantState::MaterializeView(version);
    const size_t n = NativeConstantUploadPrefix(shader, bank_size);
    if (!bytes || bytes->size() < n || (version->materialized_bytes && version->materialized_bytes < n)) return nonce;
    return NdShtMix(XXH3_64bits(bytes->data(), n), n);
  };
  if (command.shader_state) {
    parts[NdShtKeyPart::kVsConst] = bank(command.shader_state->vertex_constants, vs, kVertexConstantsSize);
    parts[NdShtKeyPart::kPsConst] = bank(command.shader_state->pixel_constants, ps, kPixelConstantsSize);
    parts[NdShtKeyPart::kBools] =
        uint64_t(command.shader_state->vertex_booleans) << 32 | command.shader_state->pixel_booleans;
  } else {
    parts[NdShtKeyPart::kVsConst] = parts[NdShtKeyPart::kPsConst] = parts[NdShtKeyPart::kBools] = nonce;
  }
  parts[NdShtKeyPart::kFixed] = NdShtMix(command.recorded_fixed_function_state_hash, HashFixedFunctionState(x));
  {
    // (every draw argument -- the key had primitive and count only: start vertex / base vertex / start index /
    // restart were missing -- and RT0's whole descriptor: pitch / MSAA word, flags, sample type)
    uint64_t h = NdShtMix(uint64_t(uint32_t(command.type)) << 40 | uint64_t(facts.prim) << 32 | facts.vertex_count,
                          uint64_t(c14.handle) << 32 | c14.address);
    const SurfaceDescriptor& rt0 = st.render_targets[0];
    for (uint64_t v : {uint64_t(rt0.format) << 32 | rt0.flags, uint64_t(rt0.width) << 32 | rt0.height,
                       uint64_t(rt0.base) << 32 | rt0.packed_dimensions, uint64_t(rt0.sample_type)})
      h = NdShtMix(h, v);
    if (command.type == CommandType::kDrawPrimitive && command.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
      DrawPrimitiveCommand d{};
      std::memcpy(&d, command.bytes.data(), sizeof(d));
      h = NdShtMix(h, uint64_t(d.start_vertex) << 32 | d.flags);
      h = NdShtMix(h, uint64_t(d.instance_flags) << 32 | d.vertex_count);
      h = NdShtMix(h, d.depth_bias_bits);
    } else if (command.type == CommandType::kDrawIndexedPrimitive &&
               command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
      DrawIndexedPrimitiveCommand d{};
      std::memcpy(&d, command.bytes.data(), sizeof(d));
      h = NdShtMix(h, uint64_t(uint32_t(d.base_vertex)) << 32 | d.start_index);
      h = NdShtMix(h, uint64_t(d.primitive_restart_enabled) << 32 | d.primitive_restart_index);
      h = command.index_buffer
              ? NdShtMix(h, NdShtMix(command.index_buffer->content_hash ? command.index_buffer->content_hash
                                                                        : command.index_buffer->generation,
                                     command.index_buffer->flags))
              : nonce;
    } else if (command.type == CommandType::kDrawPrimitiveUp &&
               command.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
      DrawPrimitiveUpCommand d{};
      std::memcpy(&d, command.bytes.data(), sizeof(d));
      h = NdShtMix(h, uint64_t(d.stride) << 32 | d.vertex_data_size);
    } else {
      h = nonce;
    }
    parts[NdShtKeyPart::kDraw] = h;
  }
  {
    uint64_t h = NdShtMix(f.t13_gen, stage13);
    uint32_t words[sizeof(command.texture_fetches[0]) / 4];
    std::memcpy(words, &command.texture_fetches[stage13], sizeof(words));
    for (uint32_t w : words) h = NdShtMix(h, w);
    parts[NdShtKeyPart::kT13] = h;
  }
  {
    uint64_t h = NdShtMix(0x7B, st.vertex_declaration);
    for (uint32_t i = 0; i < kVertexStreamCount; ++i) {
      if (const auto& vb = command.vertex_buffers[i]) {
        // (content_hash: XXH3 of the payload, a buffer with equal content is reused -- generation as a fallback)
        h = NdShtMix(h, uint64_t(i) << 56 ^ (vb->content_hash ? vb->content_hash : vb->generation));
        h = NdShtMix(h, uint64_t(st.vertex_streams[i].offset) << 32 | st.vertex_streams[i].stride);
      }
    }
    if (command.type == CommandType::kDrawPrimitiveUp) {
      uint64_t up = 0xCBF29CE484222325ull;
      for (uint8_t b : command.payload) up = (up ^ b) * 0x100000001B3ull;
      h = NdShtMix(h, up);
    }
    parts[NdShtKeyPart::kVb] = h;
  }
  {
    // Any other texture SB's pixel shader samples: its generation does not say its content (a resolve rewrites
    // a texture in place, as R0 does 13): a nonce, so such an SB never skips (none expected; keydiff=tex says so).
    // (the vertex shader's stages and both shaders' override masks count too -- the key looked at the pixel
    // shader's stock mask only -- and the special bindings a draw may sample besides `textures`)
    uint32_t used = command.used_texture_mask;
    for (const NativeShader* sh : {vs, ps})
      if (sh) used |= sh->used_texture_mask | sh->override_used_texture_mask;
    if (!used) used = 0xFFFFFFFFu;
    uint64_t h = 0x7E;
    for (uint32_t t = 0; t < kTextureStageCount; ++t)
      if (t != stage13 && (used & (1u << t)) && command.textures[t]) h = nonce;
    if (command.postfx_half_scene || command.depth_handoff_source || command.temporal_scene_binding ||
        command.temporal_scene_stage != UINT32_MAX)
      h = nonce;
    parts[NdShtKeyPart::kTex] = h;
  }
  if (r1 && r1->bytes.size() >= sizeof(ResolveCommand)) {
    // R1's own parameters (what the copy into 15 does).
    ResolveCommand r;
    std::memcpy(&r, r1->bytes.data(), sizeof(r));
    uint64_t h = 0x71;
    for (uint64_t v : {uint64_t(r.flags), uint64_t(r.source.format) << 32 | r.source.sample_type,
                       uint64_t(r.source.width) << 32 | r.source.height,
                       uint64_t(r.source_rectangle_valid), uint64_t(uint32_t(r.source_rectangle.left)) << 32 |
                           uint32_t(r.source_rectangle.top),
                       uint64_t(uint32_t(r.source_rectangle.right)) << 32 | uint32_t(r.source_rectangle.bottom),
                       uint64_t(r.destination_texture), uint64_t(r.destination_point_valid),
                       uint64_t(uint32_t(r.destination_point.x)) << 32 | uint32_t(r.destination_point.y),
                       uint64_t(r.destination_level) << 32 | r.destination_slice_or_face,
                       uint64_t(r.parameters_valid) << 32 | r.color_format, uint64_t(uint32_t(r.color_exp_bias))})
      h = NdShtMix(h, v);
    // (the destination fetch words, the clear values and the rest of the source descriptor too)
    for (uint32_t w : r.destination_fetch) h = NdShtMix(h, w);
    for (uint32_t w : r.clear_color_bits) h = NdShtMix(h, w);
    for (uint64_t v : {r.clear_depth_bits, uint64_t(r.clear_stencil) << 32 | r.depth_format,
                       uint64_t(r.source.handle) << 32 | r.source.address, uint64_t(r.source.base) << 32 | r.source.flags,
                       uint64_t(r.source.packed_dimensions)})
      h = NdShtMix(h, v);
    parts[NdShtKeyPart::kR1] = h;
  }
  const uint64_t key = parts.Hash();
  f.sb_key = key;
  f.sb_parts = parts;
  // 13 / 15 images now.
  const auto image_of = [&](uint64_t generation) -> NativeTextureImage* {
    const auto it = native_texture_images_.find(generation);
    return it != native_texture_images_.end() ? it->second.get() : nullptr;
  };
  NativeTextureImage* t13 = image_of(f.t13_gen);
  f.t13_image = t13 ? t13->resource.image : VK_NULL_HANDLE;
  const uint64_t t15_gen = r1 && r1->resolve_destination ? r1->resolve_destination->generation : 0;
  NativeTextureImage* t15 = t15_gen ? image_of(t15_gen) : nullptr;
  // T5(b).
  NdShtTailFacts t;
  t.skip_frame = skip_shadows;
  t.shadows_off = s.shadows_off;
  // quest/nfg/n3_sh.inc: R0 of this night frame was not recorded (13 holds what it would write): the frame is a T5(b)
  // hold frame for SB and R1.
  // Split (quest/m53/m53_split_rec.inc): the same for a capture / abort frame (R0 dropped, 13 unchanged)
  if (f.n3_r0_held || f.m53_r0_held) [[unlikely]] {
    t.skip_frame = true;
    t.shadows_off = false;
  }
  t.diagnostic = s.diagnostic;
  t.chain = f.chain;
  t.have_last = s.have_last;
  t.key_equal = s.have_last && key == s.last_key;
  t.sb_full = f.sb_why == NdShtSbWhy::kOk;
  t.t13_same = t13 && f.t13_gen == s.last_t13_gen && f.t13_image == s.last_t13_image;
  t.t15_same = t15 && t15_gen == s.last_t15_gen && t15->resource.image == s.last_t15_image;
  t.writes13_since = s.writes13_since;
  t.writes15_since = s.writes15_since;
  NativeSurfaceImage* c14_image = nullptr;
  if (f.chain && r1->bytes.size() >= sizeof(ResolveCommand)) {
    ResolveCommand r;
    std::memcpy(&r, r1->bytes.data(), sizeof(r));
    c14_image = GetOrCreateSurfaceImage(r.source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    f.r1_source = r.source;
  }
  // (R1 is found by c14's HANDLE, but surface images are cached per handle AND descriptor
  // (GetOrCreateSurfaceImage: SurfaceDescriptorsEqual): with another descriptor R1's source image is not the image
  // SB draws into, and the skip's claim / the clean check / the hold's repair would act on the wrong image)
  t.c14_ok = c14_image && c14_image->resource.image && c14_image->aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
             SurfaceDescriptorsEqual(st.render_targets[0], f.r1_source);
  if (t.c14_ok && t15 && r1->bytes.size() >= sizeof(ResolveCommand)) {
    // the held c14's repair copies 15 into c14, the clean skip leaves c14's image as the last executed R1 left
    // it: both equal the old path only when R1 is a plain identity copy (rules r1_plain; PlanResolveSwap r4 /
    // r14..r20 check the same for a swap).
    ResolveCommand r;
    std::memcpy(&r, r1->bytes.data(), sizeof(r));
    const uint32_t nf = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
    t.r1_plain = (nf & 7u) != 4u && !(nf & 0x300u) && NativeResolveExponent(nf) == 0 && !r.parameters_valid &&
                 !r.destination_level && !r.destination_slice_or_face &&
                 (!r.destination_point_valid || (!r.destination_point.x && !r.destination_point.y)) &&
                 (!r.source_rectangle_valid ||
                  (r.source_rectangle.left <= 0 && r.source_rectangle.top <= 0 &&
                   r.source_rectangle.right >= int32_t(c14_image->logical_width) &&
                   r.source_rectangle.bottom >= int32_t(c14_image->logical_height))) &&
                 c14_image->samples == VK_SAMPLE_COUNT_1_BIT && t15->samples == VK_SAMPLE_COUNT_1_BIT &&
                 t15->aspect == VK_IMAGE_ASPECT_COLOR_BIT && t15->format == c14_image->format &&
                 t15->width == c14_image->width && t15->height == c14_image->height &&
                 t15->logical_width == c14_image->logical_width && t15->logical_height == c14_image->logical_height;
  }
  t.r1_swap_planned = r1 && r1->resolve_swap != UINT32_MAX;
  t.streak_ready = s.clean.Ready();
  NdShtTailWhy why = NdShtDecideTail(t);
  if (why == NdShtTailWhy::kKey && f.chain && s.have_last) {
    const uint32_t diff = NdShtKeyDiff(parts, s.last_parts);
    for (size_t i = 0; i < s.win.keydiff.size(); ++i)
      if (diff & (1u << i)) ++s.win.keydiff[i];
  }
  // O-SB: is this frame a sample?
  const bool osb_free = s.oracle && !s.osb_pending && !s.readback_failed && t15 && f.chain;
  // (held and redraw-control samples count separately: at r ~ 1 held frames are rare.)
  if (osb_free && s.oracle_mode == 1 &&
      ((why == NdShtTailWhy::kSkip && ++s.osb_counter % s.oracle == 0) ||
       (why == NdShtTailWhy::kRedraw && ++s.osb_ctl_counter % s.oracle == 0))) {
    f.osb = true;
    f.osb_kind = why == NdShtTailWhy::kSkip ? NdShtOsbKind::kHeld : NdShtOsbKind::kRedraw;
    f.osb_neg = s.neg && f.osb_kind == NdShtOsbKind::kHeld;
    if (why == NdShtTailWhy::kSkip) {
      t.sample = true;
      why = NdShtDecideTail(t);  // kSample: the old tail is recorded
    }
  } else if (osb_free && s.oracle_mode == 2 && t.r1_swap_planned && why != NdShtTailWhy::kSkip &&
             ++s.osb_counter % s.oracle == 0) {
    f.osb = true;
    f.osb_kind = NdShtOsbKind::kSwap;
    f.osb_neg = s.neg != 0;
  } else if (osb_free && s.oracle_mode == 3) {
    // kC14: at = sb on a skip-eligible frame with a clean c14 (what the skip leaves in c14 without a hold),
    // at = r1 after an executed copy R1 (the r1_plain premise). Negative control: at = sb only, c14 poisoned
    // before its capture, then the old tail rewrites it (kSample).
    const bool clean = !s.c14.stale && !s.c14_dirty && c14_image && c14_image->resource.image == s.last_c14_image;
    const bool tail_runs = why != NdShtTailWhy::kSkip || !(s.bits & kNdShtTailSkip);
    if (why == NdShtTailWhy::kSkip && clean && ++s.osb_counter % s.oracle == 0) {
      f.osb = true;
      f.osb_kind = NdShtOsbKind::kC14;
      f.osb_c14_at_sb = true;
      f.osb_neg = s.neg != 0;
      if (f.osb_neg) {
        t.sample = true;
        why = NdShtDecideTail(t);  // kSample: the old tail rewrites the poisoned c14
      }
    } else if (!s.neg && tail_runs && t.r1_plain && !t.r1_swap_planned &&
               ++s.osb_ctl_counter % s.oracle == 0) {
      f.osb = true;
      f.osb_kind = NdShtOsbKind::kC14;
    }
  }
  f.tail = why;
  ++s.win.tail[size_t(why)];
  if (why == NdShtTailWhy::kSkip && (s.bits & kNdShtTailSkip)) {
    f.sb_dropped = true;
    f.r1_drop = f.r1_peek;
    ++s.win.held_skipped;
    // c14 as the old path would leave it. The bookkeeping: SB's colour claim of c14 (placement owner of c14's
    // key, its content serial), recorded now as the draw would. The bits: the old path leaves SB(13) in c14 =
    // what 15 holds (t15_same, no foreign write of 15 since); c14's image may hold anything another pass drew
    // into the same handle since, so c14 is HELD (NdShtStaleC14::Hold): its next observing touch (the same
    // handle or c14's placement key, not a full clear / a full-overwrite SB) gets 15 -> c14 first. This
    // replaces the old refusal of every frame with a foreign c14 touch (why=touches, foreign=4/frame).
    ClaimSurfaceContent(*c14_image, st.render_targets[0], false, s.submitted, command.render_phase,
                        NativePlacementOwner::WriteKind::kDrawColor);
    // (a clean c14 -- nothing wrote its image since the last executed SB, the same image -- still holds 15's
    // bits: no hold, no repair copy later)
    if (!s.c14.stale && !s.c14_dirty && c14_image->resource.image == s.last_c14_image) {
      if (!f.osb) return kNdShtDrop;
      // O-SB mode 3 at = sb (non-negative): c14 and 15 captured where SB would have run (NdShtOutside)
      ++s.win.samples;
      f.osb_t15_gen = t15_gen;
      f.osb_before_sb = true;
      return kNdShtDrop | kNdShtOutside;
    }
    s.c14.Hold();
    ++s.win.c14_holds;
    s.stale_c14 = c14;
    s.stale_c14_desc = f.r1_source;
    s.stale_t15_gen = t15_gen;
    s.stale_t15_image = t15->resource.image;
    s.stale_c14_image = c14_image->resource.image;
    return kNdShtDrop;
  }
  f.sb_executed = true;
  if (!f.chain) return act;  // not the smartblit: the caller checks it as an ordinary draw
  if (s.c14.stale) {
    const NdShtRel rel = NdShtRel(NdShtC14Relation(st.render_targets[0], s.stale_c14_desc, true));
    if (rel == NdShtRel::kSame || rel == NdShtRel::kAlias) {
      // A full-overwrite SB rewrites c14 without reading it: the swapped-out / held bits are dead. Any other SB
      // may read them: 15 -> c14 first.
      switch (NdShtStaleOnTouch(s.c14, f.sb_why == NdShtSbWhy::kOk && rel == NdShtRel::kSame
                                           ? NdShtC14Touch::kFullSb
                                           : NdShtC14Touch::kOther)) {
        case NdShtC14Act::kRepair: f.repair_c14 = true; act |= kNdShtOutside; break;
        case NdShtC14Act::kDead: ++s.win.c14_dead; break;
        default: break;
      }
    }
  }
  if (!f.c14_touched) f.c14_first_ok = f.sb_why == NdShtSbWhy::kOk;
  else f.c14_first_ok = f.c14_first_ok && f.sb_why == NdShtSbWhy::kOk;  // (only a full clear of c14 before it)
  f.c14_touched = true;
  if (f.osb) {
    ++s.win.samples;
    f.osb_t15_gen = t15_gen;
    if (f.osb_kind == NdShtOsbKind::kC14) {
      // at = sb: c14 (poisoned first on a negative sample) and 15 before SB; at = r1: after R1
      if (f.osb_c14_at_sb) {
        f.osb_before_sb = true;
        act |= kNdShtOutside;
      } else {
        f.osb_after_r1 = true;
      }
      return act;
    }
    if (f.osb_kind == NdShtOsbKind::kSwap && f.osb_neg) {
      f.osb_before_r1 = true;  // poison after SB
    } else {
      f.osb_before_sb = true;
      act |= kNdShtOutside;
    }
    f.osb_after_r1 = true;
  }
  return act;
}

// The first command after an executed R1 (CPU only): swap or copy, 15's image, T5(b) re-armed.
void Gta4NativeGraphicsSystem::NdShtAfterR1() {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  f.r1_check = false;
  const auto it = native_texture_images_.find(f.t15_gen);
  NativeTextureImage* t15 = it != native_texture_images_.end() ? it->second.get() : nullptr;
  if (f.r1_swap_planned) {
    // (ExecuteResolveSwap exchanges the images on both RecordResolve paths; swap_copy counts the content_ready =
    // false path -- the content resolved into the swapped-in image -- and a swap R1 did not run)
    const bool executed = t15 && f.c14_image_before && t15->resource.image == f.c14_image_before;
    if (executed && f.r1_content_ready) ++s.win.swap_fast;
    else ++s.win.swap_copy;
    NativeSurfaceImage* c14 =
        executed ? GetOrCreateSurfaceImage(f.r1_source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false) : nullptr;
    // (a swap of a clearing R1 -- PlanResolveSwap's generic path, flag 0x100 -- leaves c14 holding the clear
    // colour, as the old path does (RecordResolveClears runs on the swapped-in image): not swapped-out bits, and a
    // repair 15 -> c14 would replace the clear colour with SB's output)
    if (c14 && c14->resource.image && !f.r1_clears) {
      // The c14 surface now holds 15's old image; 15 holds what the old path leaves in c14.
      s.c14.Swap();
      s.stale_c14 = NdShtSurfOf(f.r1_source);
      s.stale_c14_desc = f.r1_source;
      s.stale_t15_gen = f.t15_gen;
      s.stale_t15_image = t15->resource.image;
      s.stale_c14_image = c14->resource.image;
    }
  }
  // (R1 really wrote 15 this frame: a lazily skipped resolve, gta4_native_lazy_resolves, did not.)
  if (f.poisoned_after_sb) {
    s.have_last = false;  // O-SB mode 2 negative control: 15 is NaN, not SB(13); T5(b) must not hold it
  } else if (f.sb_executed && f.chain && t15 && t15->content.last_resolved_frame == s.submitted) {
    // The old tail ran: 15 = SB(13, key) from here on (foreign touches count again from now).
    s.writes13_since = s.writes15_since = 0;
    s.have_last = true;
    s.last_key = f.sb_key;
    s.last_parts = f.sb_parts;
    // c14's image now holds SB's output = 15's bits (copy), or 15's old image (swap: s.c14 is stale already).
    NativeSurfaceImage* c14 = GetOrCreateSurfaceImage(f.r1_source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    s.c14_dirty = f.r1_swap_planned || f.r1_clears || !c14;
    s.last_c14_image = c14 ? c14->resource.image : VK_NULL_HANDLE;
    s.last_t13_gen = f.t13_gen;
    s.last_t13_image = f.t13_image;
    s.last_t15_gen = f.t15_gen;
    s.last_t15_image = t15->resource.image;
  }
}

// --------------------------------------------------------- outside work --
// The record loop, before `command`, outside any scope (the caller ended it).
void Gta4NativeGraphicsSystem::NdShtOutside(VkCommandBuffer command_buffer, const NativeCommand& command,
                                           size_t index) {
  (void)command;
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  if (f.repair) {
    f.repair = false;
    NdShtRepairClear(command_buffer);
  }
  if (f.sh1c_poison) [[unlikely]] {  // (SH1C bit 4: the drop command)
    f.sh1c_poison = false;
    NdSh1cPoison(command_buffer);
  }
  if (f.repair_c14) {
    // SH1(b) exact: 15 -> the swapped-out c14 before anything but a full-overwrite SB touches c14 (or
    // anything writes 15). Both images are R32F of one size (PlanResolveSwap r15 / r16).
    f.repair_c14 = false;
    {
      const auto it = native_texture_images_.find(s.stale_t15_gen);
      NativeTextureImage* t15 = it != native_texture_images_.end() ? it->second.get() : nullptr;
      NativeSurfaceImage* c14 =
          GetOrCreateSurfaceImage(s.stale_c14_desc, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
      if (!t15 || !c14 || t15->resource.image != s.stale_t15_image || c14->resource.image != s.stale_c14_image ||
          t15->width != c14->width || t15->height != c14->height || t15->format != c14->format ||
          t15->layout == VK_IMAGE_LAYOUT_UNDEFINED || t15->aspect != VK_IMAGE_ASPECT_COLOR_BIT ||
          c14->aspect != VK_IMAGE_ASPECT_COLOR_BIT) {
        ++s.win.c14_lost;
        s.c14_dirty = true;
        NdLog(fmt::format("sh-tail: the swapped-out c14 could not be repaired (f={} t15={} c14={})", s.frames,
                          t15 ? 1 : 0, c14 ? 1 : 0));
      } else {
        auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
        const auto& dfn = vulkan_provider->vulkan_device()->functions();
        const VkImageLayout t_layout = t15->layout;
        const VkImageLayout c_from = c14->layout;
        const VkImageLayout c_back =
            c_from == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : c_from;
        const NativeImageLayoutSynchronization t_sync = ImageLayoutSynchronization(t_layout, VK_IMAGE_ASPECT_COLOR_BIT);
        const NativeImageLayoutSynchronization c_sync = ImageLayoutSynchronization(c_from, VK_IMAGE_ASPECT_COLOR_BIT);
        const NativeImageLayoutSynchronization c_after = ImageLayoutSynchronization(c_back, VK_IMAGE_ASPECT_COLOR_BIT);
        NdLaBarrier(dfn, command_buffer, t15->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, t_layout,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t_sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    t_sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        NdLaBarrier(dfn, command_buffer, c14->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, c_from,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, c_sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    c_sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageCopy copy{};
        copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {t15->width, t15->height, 1};
        dfn.vkCmdCopyImage(command_buffer, t15->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           c14->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        NdLaBarrier(dfn, command_buffer, t15->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t_layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT, t_sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    t_sync.access | VK_ACCESS_SHADER_READ_BIT);
        NdLaBarrier(dfn, command_buffer, c14->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, c_back, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    c_after.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    c_after.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
        c14->layout = c_back;
        ++s.win.c14_repaired;
      }
    }
  }
  // quest/nfg/n3_sh.inc: the O-SB kNight captures around R0, the A0 identity capture after R1
  if (f.n3_cap_before_r0 || f.n3_cap_after_r0 || f.n3_ident_after_r1) [[unlikely]] N3ShOutside(command_buffer, index);
  // Split (quest/m53/m53_split_rec.inc): the static snapshot (d0 -> S before R0) or its restore (S -> d0 before the
  // first window draw), after the repairs above
  if (f.m53_out) [[unlikely]] {
    const uint8_t op = f.m53_out;
    f.m53_out = 0;
    M53SplitOutside(command_buffer, command, op);
  }
  if (!f.osb) return;
  const auto skip = [&](const char* why) {
    f.osb = f.osb_before_sb = f.osb_before_r1 = f.osb_after_r1 = false;
    NdLog(fmt::format("sh-osb-skip f={} kind={} reason={}", s.frames, NdShtOsbKindName(f.osb_kind), why));
  };
  // The readback is complete in the command buffer: host barrier, compared at the slot fence.
  const auto finish = [&] {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const auto& dfn = vulkan_provider->vulkan_device()->functions();
    VkMemoryBarrier host{};
    host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &host, 0, nullptr, 0, nullptr);
    s.osb_pending = true;
    s.osb_slot = active_frame_slot_ & 1u;
    s.osb_frame = s.frames;
    s.osb_latch = s.frames;
    s.osb_kind = f.osb_kind;
    s.osb_neg = f.osb_neg;
    s.osb_at_sb = f.osb_c14_at_sb;
    f.osb = f.osb_before_sb = f.osb_before_r1 = f.osb_after_r1 = false;
  };
  if (f.osb_before_sb && index == f.sb) {
    f.osb_before_sb = false;
    if (f.osb_kind == NdShtOsbKind::kC14) {
      // mode 3 at = sb: 15 -> region 0, c14 (poisoned first on a negative sample) -> region 1
      if (!NdShtCapture15(command_buffer, 0)) return skip("capture-15");
      if (f.osb_neg && !NdShtPoisonC14(command_buffer)) return skip("neg-poison");
      if (!NdShtCapture15(command_buffer, 1u | kNdShtCaptureC14)) return skip("capture-c14");
      return finish();
    }
    if (f.osb_kind == NdShtOsbKind::kSwap) {
      if (!NdShtPoisonC14(command_buffer)) return skip("poison");
    } else {
      if (!NdShtCapture15(command_buffer, 0)) return skip("capture-a");
      f.osb_a = true;
      if (f.osb_neg && !NdShtClear13(command_buffer)) return skip("neg-clear13");
    }
    return;
  }
  if (f.osb_before_r1 && index == f.r1) {
    f.osb_before_r1 = false;
    if (!NdShtPoisonC14(command_buffer)) return skip("neg-poison");
    f.poisoned_after_sb = true;
    return;
  }
  if (f.osb_after_r1 && f.r1 != SIZE_MAX && index > f.r1) {
    f.osb_after_r1 = false;
    if (!f.r1_executed) return skip("r1-not-recorded");
    {
      // (a lazily skipped R1 -- gta4_native_lazy_resolves -- leaves 15 as it was: a vacuous PASS)
      const auto it = native_texture_images_.find(f.t15_gen);
      if (it == native_texture_images_.end() || !it->second ||
          it->second->content.last_resolved_frame != s.submitted)
        return skip("r1-lazy");
    }
    if (f.osb_kind == NdShtOsbKind::kC14) {
      // mode 3 at = r1: 15 -> region 0, c14 -> region 1 (nothing ran between R1 and this command)
      if (f.r1_swap_planned) return skip("swap");
      if (!NdShtCapture15(command_buffer, 0)) return skip("capture-15");
      if (!NdShtCapture15(command_buffer, 1u | kNdShtCaptureC14)) return skip("capture-c14");
      return finish();
    }
    const uint32_t region = f.osb_kind == NdShtOsbKind::kSwap ? 0u : 1u;
    if (region == 1 && !f.osb_a) return skip("no-a");
    if (!NdShtCapture15(command_buffer, region)) return skip("capture-b");
    finish();
  }
}

// The pending d0 clear of SH1(c), recorded now (RecordResolveClears with R0's command and values).
void Gta4NativeGraphicsSystem::NdShtRepairClear(VkCommandBuffer command_buffer) {
  NdShtState& s = *nd_sht_;
  if (s.pc_cmd) {
    // The kClear form: the clear's own values over all of d0 (it was a full depth + stencil clear;
    // RecordClear / the load-op fold write float(double depth) and the stencil the same way). Outside any
    // scope; d0's layout is restored. The content claim was made when the clear was dropped.
    s.pc_cmd = false;
    NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(s.pc_d0_desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    if (!d0 || !d0->resource.image || !(d0->aspect & VK_IMAGE_ASPECT_DEPTH_BIT)) {
      NdLog(fmt::format("sh-tail: the pending d0 clear (kClear form) has no image (f={})", s.frames));
      ++s.win.sh1c_nogpu;  // (SH1C F7: a repair decided, nothing written)
      return;
    }
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const auto& dfn = vulkan_provider->vulkan_device()->functions();
    const VkImageAspectFlags aspect =
        VK_IMAGE_ASPECT_DEPTH_BIT | (s.pc_stencil ? (d0->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
    const VkImageLayout from = d0->layout;
    const VkImageLayout back =
        from == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : from;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(from, d0->aspect);
    const NativeImageLayoutSynchronization after = ImageLayoutSynchronization(back, d0->aspect);
    NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkClearDepthStencilValue value{float(std::bit_cast<double>(s.pc_clear.depth_bits)), s.pc_clear.stencil};
    const VkImageSubresourceRange range{aspect, 0, 1, 0, 1};
    dfn.vkCmdClearDepthStencilImage(command_buffer, d0->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value,
                                    1, &range);
    NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, back,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                after.stages | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                after.access | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                    VK_ACCESS_SHADER_READ_BIT);
    d0->layout = back;
    ++s.win.clear_repaired;
    return;
  }
  if (!s.pc_command) {
    ++s.win.sh1c_nogpu;  // (SH1C F7)
    return;
  }
  nd_sht_drop_clear_ = nullptr;
  if (RecordResolveClears(command_buffer, *s.pc_command, s.pc_resolve, s.submitted)) {
    ++s.win.clear_repaired;
  } else {
    NdLog(fmt::format("sh-tail: the pending d0 clear failed to record (f={})", s.frames));
    ++s.win.sh1c_nogpu;  // (SH1C F7)
  }
  s.pc_command.reset();
}

// 15 -> readback region (whole image, R32). region bit 0 = the half of the buffer; kNdShtCaptureC14 (O-SB mode
// 3): R1's source surface c14 instead of 15 (single-sampled, R32, the size of the region-0 capture).
bool Gta4NativeGraphicsSystem::NdShtCapture15(VkCommandBuffer command_buffer, uint32_t region_flags) {
  NdShtState& s = *nd_sht_;
  const uint32_t region = region_flags & 1u;
  VkImage image = VK_NULL_HANDLE;
  VkImageLayout* layout = nullptr;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspect = 0;
  uint32_t width = 0, height = 0;
  if (region_flags & kNdShtCaptureC14) {
    NativeSurfaceImage* c =
        s.f.r1_source.handle
            ? GetOrCreateSurfaceImage(s.f.r1_source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false)
            : nullptr;
    if (!c || c->samples != VK_SAMPLE_COUNT_1_BIT) return false;
    image = c->resource.image, layout = &c->layout, format = c->format, aspect = c->aspect;
    width = c->width, height = c->height;
  } else {
    const auto it = native_texture_images_.find(s.f.osb_t15_gen);
    if (it == native_texture_images_.end() || !it->second) return false;
    NativeTextureImage& t15 = *it->second;
    image = t15.resource.image, layout = &t15.layout, format = t15.format, aspect = t15.aspect;
    width = t15.width, height = t15.height;
  }
  if (aspect != VK_IMAGE_ASPECT_COLOR_BIT || *layout == VK_IMAGE_LAYOUT_UNDEFINED || !image ||
      (format != VK_FORMAT_R32_SFLOAT && format != VK_FORMAT_R32_UINT && format != VK_FORMAT_R32_SINT))
    return false;
  const VkDeviceSize bytes = VkDeviceSize(width) * height * 4;
  const VkDeviceSize part = NdLaAlign(bytes, 256);
  if (region == 0) {
    s.osb_w = width;
    s.osb_h = height;
  } else if (s.osb_w != width || s.osb_h != height) {
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  if (!s.readback.buffer || s.readback.capacity < 2 * part) {
    if (region != 0) return false;
    if (s.readback.buffer) DestroyNativeUploadBuffer(s.readback);  // (no sample pending: idle)
    s.readback = NativeUploadBuffer{};
    if (!CreateNativeUploadBuffer(NdLaAlign(2 * part, 1u << 20), s.readback, true)) {
      s.readback = NativeUploadBuffer{};
      s.readback_failed = true;
      NdLog("sh-osb: readback buffer refused (oracle off)");
      return false;
    }
    s.readback_coherent =
        (vulkan_device->memory_types().host_coherent & (1u << s.readback.memory_type)) != 0;
  }
  s.osb_region = part;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(*layout, VK_IMAGE_ASPECT_COLOR_BIT);
  // (the c14 capture: a colour attachment may be read / written by the next scope, so its stages are kept)
  const bool c14 = (region_flags & kNdShtCaptureC14) != 0;
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, *layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              sync.stages | (c14 ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VkPipelineStageFlags(0)), sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = VkDeviceSize(region) * part;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {width, height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             s.readback.buffer, 1, &copy);
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT,
              sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                  (c14 ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT
                       : VkPipelineStageFlags(0)),
              sync.access | VK_ACCESS_SHADER_READ_BIT |
                  (c14 ? VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT
                       : VkAccessFlags(0)));
  return true;
}

// O-SB mode 2: c14 (R1's source surface) cleared to a NaN.
bool Gta4NativeGraphicsSystem::NdShtPoisonC14(VkCommandBuffer command_buffer) {
  NdShtState& s = *nd_sht_;
  const size_t r1 = s.f.r1 != SIZE_MAX ? s.f.r1 : s.f.r1_peek;
  if (r1 == SIZE_MAX || r1 >= current_frame_.size()) return false;
  const NativeCommand& command = Cmd(r1);
  if (command.bytes.size() < sizeof(ResolveCommand)) return false;
  ResolveCommand r;
  std::memcpy(&r, command.bytes.data(), sizeof(r));
  NativeSurfaceImage* c14 = GetOrCreateSurfaceImage(r.source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  if (!c14 || c14->aspect != VK_IMAGE_ASPECT_COLOR_BIT || !c14->resource.image) return false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageLayout from = c14->layout;
  const VkImageLayout back =
      from == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : from;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(from, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization after = ImageLayoutSynchronization(back, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, c14->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, from,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
              sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkClearColorValue poison{};
  for (uint32_t& word : poison.uint32) word = kNdShtPoisonBits;
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  dfn.vkCmdClearColorImage(command_buffer, c14->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           &poison, 1, &range);
  NdLaBarrier(dfn, command_buffer, c14->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, back, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT,
              after.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
              after.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                  VK_ACCESS_TRANSFER_READ_BIT);
  c14->layout = back;
  return true;
}

// O-SB mode 1 negative control: 13 cleared to 0.5 (depth or colour) before SB.
// The poison is a write of 13 that A2's night reference must see - it is dropped, so the next night frame records
// R0 again (kFirst) and 13 is restored as on the emulated path, instead of A2 holding the poisoned 13 until dawn.
// (t13_writes is not bumped: it feeds T-hold's O-HOLD, whose behaviour under SH1's own negative control stays as it
// was.) A negative-control run invalidates the night reference.
bool Gta4NativeGraphicsSystem::NdShtClear13(VkCommandBuffer command_buffer) {
  NdShtState& s = *nd_sht_;
  s.n3_ref = NdShtState::N3NightRef{};
  const auto it = native_texture_images_.find(s.f.t13_gen);
  if (it == native_texture_images_.end() || !it->second) return false;
  NativeTextureImage& t = *it->second;
  if (!t.resource.image || t.layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      !(t.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
    return false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageAspectFlags aspect = t.aspect;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(t.layout, aspect);
  NdLaBarrier(dfn, command_buffer, t.resource.image, aspect, t.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              sync.stages, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkImageSubresourceRange range{aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  if (aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) {
    const VkClearDepthStencilValue value{0.5f, 0};
    dfn.vkCmdClearDepthStencilImage(command_buffer, t.resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    &value, 1, &range);
  } else {
    VkClearColorValue value{};
    for (float& c : value.float32) c = 0.5f;
    dfn.vkCmdClearColorImage(command_buffer, t.resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value,
                             1, &range);
  }
  NdLaBarrier(dfn, command_buffer, t.resource.image, aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, t.layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, sync.access | VK_ACCESS_SHADER_READ_BIT);
  return true;
}

// --------------------------------------------------------------- planner --
// PlanResolveSwap, at its reject(22) (nothing in this frame overwrites the surface after the
// resolve): SH1(b) for R1 of the remembered chain. (never reached -- R1 was rejected r3 earlier by
// address-only matches; NdShtScanIgnores lets the scan pass them.)
bool Gta4NativeGraphicsSystem::NdShtSwapRule(const NativeCommand& command, const ResolveCommand& resolve) {
  NdShtState& s = *nd_sht_;
  if (!(REXCVAR_GET(gta4_quest_nd_sh) & kNdShtTailSwap)) return false;
  // T-hold T2 (quest/m28/m28_thold.inc, gta4_quest_thold_sbr): this frame keeps the map by the title's record,
  // known before PrepareFrameTextures: R1 stays a resolve, so T5(b) can drop SB and R1.
  if (thold_sbr_hold_) return false;
  if (!s.rem_c14.valid() || resolve.source.handle != s.rem_c14.handle ||
      resolve.source.address != s.rem_c14.address || resolve.source.format != s.rem_c14.format ||
      !SurfaceDescriptorsEqual(resolve.source, s.rem_c14_desc))  // (SB's image is the one swapped)
    return false;
  if (!command.resolve_destination || command.resolve_destination->generation != s.rem_t15_gen) return false;
  if (!s.c14_first.Ready() || !s.last_sb_ok) {
    ++s.win.swap_refused;
    return false;
  }
  // gta4_quest_n3 bit 4: a kNight frame predicted to hold plans no R1 swap either (FinalizePlannedResolveSwaps
  // would execute a planned swap anyway; T5(b) refuses kSwapPlanned). Checked last, so the refusal is counted only
  // where today's rule would swap (n3_night_swap_refused_: the A2 R1-copy cost).
  if (thold_night_noswap_) [[unlikely]] {
    n3_night_swap_refused_ = true;
    return false;
  }
  ++s.win.swap_planned;
  return true;
}

// PlanResolveSwap's reject of R1 (P-S0 item 6).
void Gta4NativeGraphicsSystem::NdShtNoteReject(const NativeCommand& command, uint32_t reason) {
  NdShtState& s = *nd_sht_;
  if (command.type != CommandType::kResolve || command.bytes.size() < sizeof(ResolveCommand) ||
      !s.rem_c14.valid())
    return;
  ResolveCommand r;
  std::memcpy(&r, command.bytes.data(), sizeof(r));
  if (!NdShtSameMem(r.source, s.rem_c14)) return;
  // (R1 itself = c14's handle into 15; the others share c14's handle or address word)
  const bool r1 = r.source.handle == s.rem_c14.handle && command.resolve_destination &&
                  command.resolve_destination->generation == s.rem_t15_gen;
  if (r1) s.r1_reject = reason;
  auto& counts = r1 ? s.r1_rejects : s.other_rejects;
  if (reason < counts.size()) ++counts[reason];
}

// PlanResolveSwap's dead-surface scan, at a later command matching the resolved surface by handle OR address
// (its same_memory): true = not a touch, for R1 of the remembered chain with bit 2 only (R1 got r3 from the 2
// later resolves / draws of another handle that only share c14's address word). Another handle is another image
// (surface images are keyed by handle) and, without c14's placement key, cannot materialize from c14, so
// nothing of c14's swapped-out bits is observable through it; a real touch (the same handle or c14's key) still
// rejects, and the swapped-out c14 rule (NdShtStaleOnTouch) repairs any touch the scan did not foresee.
bool Gta4NativeGraphicsSystem::NdShtScanIgnores(const NativeCommand& command, const ResolveCommand& resolve,
                                               const SurfaceDescriptor& other) {
  NdShtState& s = *nd_sht_;
  if (!(REXCVAR_GET(gta4_quest_nd_sh) & kNdShtTailSwap) || !s.rem_c14.valid() ||
      resolve.source.handle != s.rem_c14.handle || resolve.source.address != s.rem_c14.address ||
      !command.resolve_destination || command.resolve_destination->generation != s.rem_t15_gen)
    return false;
  if (NdShtRel(NdShtC14Relation(other, resolve.source, true)) != NdShtRel::kAddrOnly) return false;
  ++s.win.scan_ignored;
  return true;
}

// ------------------------------------------------------------- frame end --
void Gta4NativeGraphicsSystem::NdShtEndFrame() {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  nd_sht_drop_clear_ = nullptr;
  if (s.cap_set) {
    g_quest_debug_draw.index_cap = s.saved_cap;
    s.cap_set = false;
  }
  if (f.r1_check) NdShtAfterR1();
  if (f.osb) {
    NdLog(fmt::format("sh-osb-skip f={} kind={} reason={}", s.frames, NdShtOsbKindName(f.osb_kind),
                      f.r1 == SIZE_MAX ? "no-r1" : "no-after"));
    f.osb = false;
  }
  // The streaks ((b): 120 frames of c14 born from a full-overwrite SB; T5(b): 120 clean).
  s.clean.Frame(f.writes_foreign == 0);  // (foreign writes of 13 / 15 only; c14 touches are held / repaired)
  // (a first draw after R0 that is not the recognized smartblit breaks the trust too)
  s.c14_first.Frame((!f.c14_touched || f.c14_first_ok) && !f.c14_after_r1 && (f.sb == SIZE_MAX || f.chain));
  if (f.chain) {
    s.rem_c14 = f.c14;
    s.rem_c14_desc = f.c14_desc;
    s.rem_d0 = f.d0;
    s.rem_t13_gen = f.t13_gen;
    s.rem_r0_flags = f.r0_flags;
    if (f.t15_gen) s.rem_t15_gen = f.t15_gen;
  }
  // Ceiling arm 1 (quest/m28/m28_ceiling.inc): the tail of an arm frame (not one: a bool test).
  M28ShskipNoteTail(f.chain && f.sb_executed, f.r1_executed, f.r1_executed && !f.r1_swap_planned,
                    f.m28_seeded ? 1u : f.m28_armed ? 2u : 0u);
  // T-hold (quest/m28/m28_thold.inc): the same on a T-hold part (the seed by the record, T2's SB / R1).
  if (thold_frame_) [[unlikely]]
    TholdNoteTail(f.chain && f.sb_executed, f.r1_executed, f.r1_executed && !f.r1_swap_planned,
                  f.m28_seeded ? 1u : f.m28_armed ? 2u : 0u);
  // quest/nfg/n3_sh.inc: the A1 / A2 counters, the A0 night shape (off: a null test).
  if (n3_) [[unlikely]] N3ShEndFrame();
  NdShtState::Win& w = s.win;
  ++w.frames;
  if (s.skip_frame) ++w.skip_frames;
  if (s.probe) NdShtProbeEndFrame();
  if (w.frames >= kNdShtLogFrames) {
    std::string why, sb, keydiff, fk;
    for (size_t i = 0; i < w.tail.size(); ++i)
      if (w.tail[i]) why += fmt::format("{}{}:{}", why.empty() ? "" : ",", NdShtTailWhyName(NdShtTailWhy(i)), w.tail[i]);
    for (size_t i = 0; i < w.sb.size(); ++i)
      if (w.sb[i]) sb += fmt::format("{}{}:{}", sb.empty() ? "" : ",", NdShtSbWhyName(NdShtSbWhy(i)), w.sb[i]);
    for (size_t i = 0; i < w.keydiff.size(); ++i)
      if (w.keydiff[i])
        keydiff += fmt::format("{}{}:{}", keydiff.empty() ? "" : ",", NdShtKeyPartName(NdShtKeyPart(i)), w.keydiff[i]);
    for (size_t i = 0; i < w.fk.size(); ++i)
      if (w.fk[i]) fk += fmt::format("{}{}:{}", fk.empty() ? "" : ",", NdShtFkName(NdShtFk(i)), w.fk[i]);
    NdLog(fmt::format(
        "sh-tail frames={} bits=0x{:X} skip_frames={} held_skipped={} samples={} swap_planned={} "
        "swap_fast={} swap_copy={} swap_refused={} scan_ignored={} clear_dropped={} clear_cmd={} clear_dead={} "
        "clear_repaired={} clear_forgotten={} pending={} foreign={} alias={} late={} c14_stale={} c14_holds={} "
        "c14_dead={} c14_repaired={} c14_lost={} c14_forgotten={} streak_clean={} streak_c14={} why=[{}] sb=[{}] "
        "keydiff=[{}] fk=[{}]",
        w.frames, s.bits, w.skip_frames, w.held_skipped, w.samples, w.swap_planned, w.swap_fast,
        w.swap_copy, w.swap_refused, w.scan_ignored, w.clear_dropped, w.clear_cmd, w.clear_dead, w.clear_repaired,
        w.clear_forgotten, s.pc.pending ? 1 : 0, w.foreign, w.alias, w.late, s.c14.stale ? 1 : 0, w.c14_holds,
        w.c14_dead, w.c14_repaired, w.c14_lost, w.c14_forgotten, s.clean.frames, s.c14_first.frames, why, sb,
        keydiff, fk));
    // SH1C: deferred / dead (skipped for good) / repaired / forgotten, what the exact relation ignored and which
    // touches repaired (kind/relation). Only while SH1(c) can act (bit 4 / sh1c / counts).
    if ((s.bits & kNdShtDeadClear) || s.sh1c || w.clear_dropped || w.clear_repaired) {
      std::string ign, rep;
      for (size_t i = 0; i < w.sh1c_ign.size(); ++i)
        if (w.sh1c_ign[i])
          ign += fmt::format("{}{}:{}", ign.empty() ? "" : ",", NdShtD0RelName(NdShtD0Rel(i)), w.sh1c_ign[i]);
      for (size_t i = 0; i < w.sh1c_rep.size(); ++i)
        if (w.sh1c_rep[i])
          rep += fmt::format("{}{}/{}:{}", rep.empty() ? "" : ",",
                             NdShtD0KindName(NdShtD0Kind(i / size_t(NdShtD0Rel::kCount))),
                             NdShtD0RelName(NdShtD0Rel(i % size_t(NdShtD0Rel::kCount))), w.sh1c_rep[i]);
      std::string blind;
      uint64_t repsum = 0;
      for (const uint64_t n : w.sh1c_rep) repsum += n;
      for (size_t i = 0; i < w.sh1c_blind.size(); ++i)
        blind += fmt::format("{}{}:{}", i ? "," : "", NdSh1cSiteName(NdSh1cSite(i)), w.sh1c_blind[i]);
      // (repsum = repairs decided (rep), = repaired + nogpu; F1: blind / armed / poison / wneg; F2: calls / memo; F5:
      // deadimg; F8: rform)
      NdLog(fmt::format("sh1c bits=0x{:X} mode=0x{:X} frames={} deferred={} dead={} repaired={} forgotten={} pending={} "
                        "carried={} age_max={} oldmis={} ign=[{}] rep=[{}] repsum={} nogpu={} deadimg={} rform={} "
                        "blind=[{}] armed={} poison={} wneg={} calls={} memo={}",
                        s.bits, s.sh1c, w.frames, w.clear_dropped, w.clear_dead, w.clear_repaired, w.clear_forgotten,
                        s.pc.pending ? 1 : 0, w.sh1c_carried, w.sh1c_age_max, w.sh1c_oldmis, ign, rep, repsum,
                        w.sh1c_nogpu, w.sh1c_deadimg, w.sh1c_rform, blind, w.sh1c_armed, w.sh1c_poison, w.sh1c_wneg,
                        w.sh1c_calls, w.sh1c_memo_hits));
    }
    w = NdShtState::Win{};
    s.touch_logged = 0;
    s.sh1c_logged = 0;
    s.sh1c_blind_logged = 0;
  }
  s.r1_reject = UINT32_MAX;  // (the next frame's PlanResolveSwap runs before its NdShtFrameBegin)
}

// ------------------------------------------------------------ readback --
void Gta4NativeGraphicsSystem::NdShtOnSlotCompleted(uint32_t slot) {
  if (!nd_sht_) [[likely]] return;
  NdShtState& s = *nd_sht_;
  if (!s.osb_pending || slot != s.osb_slot || s.frames == s.osb_latch || !s.readback.mapping) return;
  s.osb_pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  if (!s.readback_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.readback.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  ++s.osb_samples;
  const uint8_t* a = s.readback.mapping;
  const uint8_t* b = a + s.osb_region;
  const size_t pitch = size_t(s.osb_w) * 4;
  const NdShtDiff d = s.osb_kind == NdShtOsbKind::kSwap ? NdShtCountNan(a, s.osb_w, s.osb_h, pitch)
                                                      : NdShtCompareR32(a, b, s.osb_w, s.osb_h, pitch);
  const char* verdict = NdShtOsbVerdict(s.osb_kind, s.osb_neg, d, uint64_t(s.osb_w) * s.osb_h);
  const std::string_view v(verdict);
  if (v == "PASS") ++s.cum_pass;
  else if (v == "DIFF") ++s.cum_diff;
  else if (v == "seen") ++s.cum_seen;
  else if (v == "same") ++s.cum_same;
  else if (v == "BLIND") ++s.cum_blind;
  else if (v == "INVALID") ++s.cum_invalid;
  else ++s.cum_neg_ok;
  const std::string first = d.first_x >= 0 ? fmt::format("{},{}", d.first_x, d.first_y) : std::string("-");
  const std::string bbox = d.first_x >= 0 ? fmt::format("{},{},{},{}", d.bx0, d.by0, d.bx1, d.by1) : std::string("-");
  NdLog(fmt::format("sh-osb n={} f={} kind={} at={} neg={} size={}x{} px={} diff={} nan={} first={} bbox={} "
                    "max_ulp={} verdict={} cum: pass={} diff={} seen={} same={} neg_ok={} blind={} invalid={}",
                    s.osb_samples, s.osb_frame, NdShtOsbKindName(s.osb_kind),
                    s.osb_kind != NdShtOsbKind::kC14 ? "-" : s.osb_at_sb ? "sb" : "r1", s.osb_neg ? 1 : 0, s.osb_w,
                    s.osb_h, d.px, d.diff, d.nan, first, bbox, d.max_ulp, verdict, s.cum_pass, s.cum_diff,
                    s.cum_seen, s.cum_same, s.cum_neg_ok, s.cum_blind, s.cum_invalid));
}

// Teardown (with the other ND objects).
void Gta4NativeGraphicsSystem::NdShtRelease() {
  nd_sht_frame_ = nd_sht_probe_on_ = nd_sht_probe_scope_ = false;
  nd_sht_drop_clear_ = nullptr;
  if (!nd_sht_) return;
  if (nd_sht_->readback.buffer) DestroyNativeUploadBuffer(nd_sht_->readback);
  nd_sht_->readback = NativeUploadBuffer{};
  nd_sht_.reset();
}

#include "deferred/nd_sh_probe.inc"
