// R3 planner logic: the pure decisions of W1 (eye-window copies), D1a (ps41 without a depth-stencil attachment) and
// the coverage test of the cross-frame debts that D1..D5 share. Standalone (std only, no Vulkan): included by
// nd_r3_common.h (inside rex::graphics::gta4_native in graphics_system.cpp), by quest/stereo/stereo_tape.cpp (global
// scope: the W1 clamp is decided in the stereo layer) and by the host tests
// quest/deferred/tests/nd_r3_plan_tests.cpp. #pragma once.
//
// EYE WINDOWS AND W-FRAMES. Every frame the stereo layer either renders the eye windows (E(F) = the window rectangle
// of each eye) or whole eyes (every 32nd frame, debug.gta4.eye_window_refresh; E(F) = the whole image). A W-frame is
// a frame whose W1 copies must run whole: the whole-eye frame itself, the frame after it, a frame whose windows
// differ from the previous frame's, and the frame after that (NdR3WindowFrameBits; the stereo layer computes the
// bits once per frame in UpdateEyeWindows).
//
// W1 PROOF (exact, both eyes). Copy src -> dst on frame F (529 -> 805, 810 -> 822: eye images,
// depth (+ stencil), whole image, image extents equal). Old path: dst = src everywhere after the
// copy. New path: only E(F) is copied (each eye its own window: left image / right twin). Claim:
// after the clamped copy dst = src everywhere. Induction over the executed copies of the pair:
//   * the previous executed copy of the pair (frame F-1, or earlier this frame) left dst = src
//     everywhere (a full copy, or a clamped one by induction);
//   * since then nothing else wrote dst (dst_other_write < last.order: the stereo layer stamps
//     every scope attachment and every transfer / clear destination);
//   * since then src changed only inside E(F): every write of src after the last copy was a
//     scope clamped to its frame's eye window (src_full_write < last.order: whole-eye, mixed,
//     shared, multiview scopes and transfers / clears into src are "unwindowed" and stamp
//     full_write), and the frames involved (F-1 after its copy, F before this copy) have the
//     windows E(F-1) = E(F) (no W reason on F: not whole, previous not whole, not changed);
// so for p outside E(F): dst(p) = src(p) at the previous copy = src(p) now; inside E(F) the
// clamped copy writes src(p). Equal to the old path's full copy. Outside a recorded stereo frame,
// with the windows off or on any W reason the copy stays whole (outcome != clamped).
//
// D1a PROOF (ps41 without DS). ps41 (flow 1086-1090) with the depth test off and the stencil test ALWAYS on every
// face used, writing no stencil (all ops KEEP or write mask 0):
// no fragment is discarded or changed by the depth-stencil attachment and the attachment is not
// written, so its colour output does not depend on whether the attachment is bound
// (NdR3D1aNoDepthStencilEffect). The pipeline is the same but for the depth-stencil format
// (GetOrCreateDrawPipeline keys it: depth_stencil_attachment_active / depth format). The scope's
// stereo treatment must be the one it gets with the attachment (same kind / windows, and the same
// rate-map status: FoveationFor foveates only scopes with a depth attachment, so at VRS 4 D1a is
// refused). The resolve clear P4 of d529 before ps41 is then not recorded: debt (a) below.
//
// DEBTS (the table: nd_r3_common.h ND_R3_DEBTS_API). An item that skips a write the old path makes leaves a debt:
// what the old path would have written (value / copy source), where (per-eye areas of the skipped scope's stereo
// treatment) and into what (the renderer object and its VkImage). A debt is settled
//   * discharged (free): the first later write of the object replaces every texel of the debt
//     before anything reads it (NdR3DebtCovered: the same aspects, a live scope, areas
//     containing the debt's areas);
//   * paid: the skipped operation is recorded late, before the first observer: at the start of a
//     frame that takes the old path or where the item is off / refused (all debts, in the order
//     kNdR3DebtPayOrder: copies before clears), before a reader the planner does not know, before a write that does
//     not cover it, or by the item itself;
//   * dropped: the object was destroyed (the old path's content goes with it).
// Payments write exactly the debt's areas (explicit per-eye areas, no window clamp of the frame of
// payment), so a debt incurred on a whole-eye frame or before a window change is paid exactly.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// A per-eye render area (VkRect2D without the Vulkan header).
struct NdR3Rect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

// outer contains inner (an empty inner is contained in anything).
inline bool NdR3AreaContains(const NdR3Rect& outer, const NdR3Rect& inner) {
  if (!inner.width || !inner.height) return true;
  return inner.x >= outer.x && inner.y >= outer.y &&
         int64_t(inner.x) + inner.width <= int64_t(outer.x) + outer.width &&
         int64_t(inner.y) + inner.height <= int64_t(outer.y) + outer.height;
}
inline bool NdR3AreaEqual(const NdR3Rect& a, const NdR3Rect& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// ---- eye windows --------------------------------------------------------------------
inline constexpr uint32_t kNdR3WinOn = 1u;           // this frame renders eye windows
inline constexpr uint32_t kNdR3WinWhole = 2u;        // whole-eye frame (windows off)
inline constexpr uint32_t kNdR3WinAfterWhole = 4u;   // the previous frame was whole (or unknown)
inline constexpr uint32_t kNdR3WinChanged = 8u;      // windows differ from the previous frame's
inline constexpr uint32_t kNdR3WinAfterChange = 16u; // the previous frame's windows had changed
inline constexpr uint32_t kNdR3WFrameMask =
    kNdR3WinWhole | kNdR3WinAfterWhole | kNdR3WinChanged | kNdR3WinAfterChange;

// on: windows this frame; prev_valid: a previous frame exists; prev_on: it had windows; changed:
// this frame's window fractions differ from the previous frame's; prev_changed: the previous
// frame's did. (The stereo layer keeps the history; whole frames compare the fractions too.)
inline uint32_t NdR3WindowFrameBits(bool on, bool prev_valid, bool prev_on, bool changed,
                                    bool prev_changed) {
  uint32_t bits = on ? kNdR3WinOn : kNdR3WinWhole;
  if (!prev_valid || !prev_on) bits |= kNdR3WinAfterWhole;
  if (changed) bits |= kNdR3WinChanged;
  if (prev_changed) bits |= kNdR3WinAfterChange;
  return bits;
}
inline bool NdR3IsWFrame(uint32_t bits) {
  return !(bits & kNdR3WinOn) || (bits & kNdR3WFrameMask) != 0;
}

// ---- W1 decision (stereo layer, WCopyImage of an armed copy) ----------------------------------
enum NdR3W1Outcome : uint32_t {
  kNdR3W1NotArmed = 0,   // not a W1 copy (renderer did not arm it)
  kNdR3W1Clamped,        // copied over the eye windows only
  kNdR3W1NoTwin,         // not a recorded stereo frame / not eye images with twins
  kNdR3W1WFrame,         // windows off or a W-frame: whole copy
  kNdR3W1Region,         // not one whole-image region per aspect, or extents differ
  kNdR3W1NoHistory,      // no executed copy into dst known (tracking just started)
  kNdR3W1OtherSource,    // dst's last copy came from another image
  kNdR3W1Gap,            // dst's last copy was not on the previous frame (nor this one)
  kNdR3W1DstWritten,     // dst was written by something else since its last copy
  kNdR3W1SrcUnwindowed,  // src got an unwindowed write since dst's last copy
  kNdR3W1NoRect,         // the eye window rectangle of this image size is unavailable
  kNdR3W1Count
};
inline constexpr const char* kNdR3W1OutcomeNames[kNdR3W1Count] = {
    "-", "clamped", "notwin", "wframe", "region", "nohist", "othersrc", "gap", "dstwr", "srcfull",
    "norect"};

// The last executed copy into an image (stereo-layer tracking; orders are a monotonic counter of
// tracked events, frames the stereo frame serial).
struct NdR3W1Copy {
  bool valid = false;
  uint64_t src = 0;     // source VkImage
  uint64_t frame = 0;   // stereo frame serial of the copy
  uint64_t order = 0;   // tracking order of the copy
};
struct NdR3W1Facts {
  bool twin = false;            // both images are eye images with twins (recorded frame)
  uint32_t window_bits = 0;     // NdR3WindowFrameBits of this frame
  bool regions_full = false;    // every region: offsets 0, extent = the whole (equal) images
  NdR3W1Copy last;              // dst's last executed copy
  uint64_t src = 0;             // this copy's source
  uint64_t frame = 0;           // this frame's serial
  uint64_t dst_other_write = 0; // order of dst's last write other than a copy (0 none)
  uint64_t src_full_write = 0;  // order of src's last unwindowed write (0 none)
  bool rects = false;           // both eyes' window rectangles exist for the image size
};
inline uint32_t NdR3W1Decide(const NdR3W1Facts& f) {
  if (!f.twin) return kNdR3W1NoTwin;
  if (NdR3IsWFrame(f.window_bits)) return kNdR3W1WFrame;
  if (!f.regions_full) return kNdR3W1Region;
  if (!f.last.valid) return kNdR3W1NoHistory;
  if (f.last.src != f.src) return kNdR3W1OtherSource;
  if (f.last.frame != f.frame && f.last.frame + 1 != f.frame) return kNdR3W1Gap;
  if (f.dst_other_write > f.last.order) return kNdR3W1DstWritten;
  if (f.src_full_write > f.last.order) return kNdR3W1SrcUnwindowed;
  if (!f.rects) return kNdR3W1NoRect;
  return kNdR3W1Clamped;
}

// ---- D1a (ps41 without a depth-stencil attachment) --------------------------------------------
// Xenos encodings: CompareFunction kAlways = 7, StencilOp kKeep = 0.
struct NdR3DepthStencilState {
  uint32_t depth_enable = 0, depth_function = 0, depth_write = 0;
  uint32_t stencil_enable = 0, two_sided = 0;
  uint32_t func = 0, write_mask = 0, pass = 0, fail = 0, depth_fail = 0;            // front (cw)
  uint32_t ccw_func = 0, back_write_mask = 0, ccw_pass = 0, ccw_fail = 0, ccw_depth_fail = 0;
};
inline constexpr uint32_t kNdR3XenosAlways = 7;
// True: the bound depth-stencil attachment neither changes nor discards a fragment and is not
// written (the depth test is off or ALWAYS without writes; the stencil test is off, or ALWAYS
// without writes on every face the draw uses).
inline bool NdR3D1aNoDepthStencilEffect(const NdR3DepthStencilState& s) {
  const bool depth_none =
      !s.depth_enable || (s.depth_function == kNdR3XenosAlways && !s.depth_write);
  if (!depth_none) return false;
  if (!s.stencil_enable) return true;
  const bool front_none = s.func == kNdR3XenosAlways &&
                          (s.write_mask == 0 || (s.pass == 0 && s.fail == 0 && s.depth_fail == 0));
  const bool back_none =
      !s.two_sided || (s.ccw_func == kNdR3XenosAlways &&
                       (s.back_write_mask == 0 ||
                        (s.ccw_pass == 0 && s.ccw_fail == 0 && s.ccw_depth_fail == 0)));
  return front_none && back_none;
}

// ---- debts --------------------------------------------------------------------------
// The open / payer / order part of NdR3Debts is in nd_r3_common.h (ND_R3_DEBTS_API: kNdR3DebtA..E,
// NdR3DebtSet, NdR3DebtSupersede, NdR3PayDebts). Each owner keeps its debt's payload; the coverage
// test below is shared: where a skipped write would have written and whether a later write
// replaces it.
//
// The per-eye areas of a write (quest_stereo::ScopeTreatment without Vulkan): kind 0 not a
// recorded stereo frame (one image), 1 eye scope (left image over `left`, right twin over
// `right`), 2 mixed (not replayed for the right eye), 3 shared (one image over `left`).
struct NdR3DebtArea {
  uint32_t kind = 0;
  bool live = true;  // begun on the device (not dead-skipped, not multiview)
  NdR3Rect left, right;
};

// A write of `write_aspects` over `write` replaces every texel a debt of `debt_aspects` over
// `debt` holds (so the debt is discharged before anything reads it).
inline bool NdR3AreaCovered(const NdR3DebtArea& debt, uint32_t debt_aspects,
                            uint32_t write_aspects, const NdR3DebtArea& write) {
  if ((debt_aspects & ~write_aspects) != 0 || !write.live) return false;
  switch (debt.kind) {
    case 1:  // eye: both eyes' areas
      return write.kind == 1 && NdR3AreaContains(write.left, debt.left) &&
             NdR3AreaContains(write.right, debt.right);
    case 0:  // one image (no stereo frame)
    case 3:  // shared
      return write.kind == debt.kind && NdR3AreaContains(write.left, debt.left);
    default:
      return false;  // mixed: never incurred
  }
}

// ---- D2 owns D1's drops at VRS >= 2x2 under R4 0x10 -----
// D2's window (805 -> views of G, nd_r3_chain.inc) is fixed at prepare: the walk binds every reader
// in [X, E) to G's view, which cannot be undone. When the window passed D1's dropped writes of G
// (P4's depth clear, ps41's attachment; NdR3RenameScan::through_dropped, per write in
// g_nd_r3_plan.d2_through_mask) those writes must not happen at record, whatever D1a / R4 decide
// later (R4's plan, commit, latch and its ps41 refusal all come after D2's plan; R3 old-path frames
// are armed at record). So with R4 0x10 asked for:
//   * prepare: P4 is passed only when its prepare-time shape lets it become debt (a) at record
//     (g_nd_r3_plan.p4_ownable, NdR3D2P4Ownable) - otherwise the window ends at P4 and pays the
//     copy there, as before;
//   * P4: deferred as debt (a) also when D1a would keep it for the foveation (a CLEAR is not
//     rasterized: the debt's value and per-eye areas do not depend on the shading rate) and on R3
//     old-path frames (d1_frame false): NdR3D1P4Wanted / NdR3D1P4FsrGate;
//   * ps41: where D1a would keep its depth-stencil (open scope, treatment, foveation, not planned,
//     diagnostic FRAME), it keeps G attached LOAD / STORE but its own scope neither pays (b) nor
//     settles (a) ("transparent", NdR3Ps41Transparent / NdR3D2ScopeDecide). ps41 has no
//     depth-stencil effect (NdR3D1aNoDepthStencilEffect), so its colour equals the old path's (same
//     scope, treatment, pipeline) and G after its scope equals G before (LOAD + STORE without
//     writes is lossless: checked on the scope's own attachments). G then goes back to
//     SHADER_READ_ONLY before the next scope (the readers' descriptors).
// Readers in [X, E) read G before P4 = the old 805; debt (a) is settled by the unchanged R3 rules
// after (b). Any other outcome is an exactness violation (a wrong frame, counted miss_p4 /
// miss_ps41, at most one per frame in miss=; the run FAILs on it): P4's record-time shape (explicit
// clear from the surface's content / the rectangle's far edge, reflection, MSAA, aspects, view), a
// dead / multiview / non-eye scope, a carried debt (a); ps41 substituted (a variant / per-draw
// probe), joining an open scope, no content, no debt (a) of this frame, its scope attaching another
// view of G or not LOAD / STORE.
enum : uint32_t {
  kNdR3D2vThrough = 0,  // P4 reached on a frame whose D2 window passes D1's drops
  kNdR3D2vP4Def,        // P4 deferred on such a frame
  kNdR3D2vP4Fsr,        // ... of which D1a / R4 would have kept it (foveation, R4 not owning P4)
  kNdR3D2vPs41Tr,       // ps41 transparent (G attached, not written, nothing paid at its scope)
  kNdR3D2vRestore,      // G back to SHADER_READ_ONLY after ps41's scope (a barrier recorded)
  kNdR3D2vOldPath,      // through frames that are R3 old-path frames (the M4 hole, now exact)
  kNdR3D2vMissP4,       // P4 recorded although the window passed it (wrong frame: d2 broken)
  kNdR3D2vMissPs41,     // ps41 wrote / settled G although the window passed it (wrong frame)
  kNdR3D2vFailsafeOff,  // through frames with the fail-safe switched off (negative control)
  kNdR3D2vCount
};
inline constexpr const char* kNdR3D2vNames[kNdR3D2vCount] = {
    "through", "p4_def", "p4_fsr", "ps41_tr", "g_restore", "oldpath", "miss_p4", "miss_ps41",
    "failsafe_off"};

// P4 may be deferred at all (then the usual shape checks follow): D1 planned this frame at record,
// or D2's window passed it.
inline bool NdR3D1P4Wanted(bool d1_frame, bool d2_through) { return d1_frame || d2_through; }
// P4's foveation gate: 0 keep (kept_fsr: ps41's attached scope would be foveated, the detached one
// not), 1 defer, 2 defer because D2's window passed it (R4 does not own P4 this frame).
inline uint32_t NdR3D1P4FsrGate(bool foveated, bool r4_owns_p4, bool d2_through) {
  if (!foveated || r4_owns_p4) return 1;
  return d2_through ? 2u : 0u;
}
// Prepare: may D2's window pass P4 under 0x10 (P4's shape known before record)? A load-op clear
// (gta4_native_lossless_resolve_optimization with a full rectangle: no vkCmdClearAttachments, the
// record-time explicit_clear), no materialization of G before the deferred clear
// (gta4_native_clear_skips_materialization; the same condition D4's debt (e) needs), the resolve
// rectangle from the origin (its far edge is clamped against the surface at record: checked there).
inline bool NdR3D2P4Ownable(bool lossless_resolve, bool clear_skips_materialization,
                            bool rect_valid, int32_t rect_left, int32_t rect_top) {
  return lossless_resolve && clear_skips_materialization &&
         (!rect_valid || (rect_left <= 0 && rect_top <= 0));
}

// ps41 where D1a keeps its depth-stencil: may it stay attached without anything paid or settled?
struct NdR3Ps41Facts {
  bool d2_through = false;    // D2's window passed ps41 (and D2's window is open at record)
  bool diag = false;          // the recorded draw is not ps41's own (a variant / per-draw probe
                              // substitutes it): its depth-stencil effect is unknown. Diagnostic
                              // FRAMES alone record ps41 itself (transparent there too)
  bool joins_open = false;    // ps41 joins the open scope (same target): no scope of its own
  bool debt_a_open = false;   // debt (a) open, opened by THIS frame's P4
  bool ds_attached = false;   // the target attaches d1's surface with d1's view (depth-stencil on)
  bool content = false;       // current placement content of depth and stencil (no materialization)
  bool no_ds_effect = false;  // NdR3D1aNoDepthStencilEffect of ps41's state
};
inline bool NdR3Ps41Transparent(const NdR3Ps41Facts& f) {
  return f.d2_through && !f.diag && !f.joins_open && f.debt_a_open && f.ds_attached && f.content &&
         f.no_ds_effect;
}

// A scope about to begin while a transparent ps41 or G's layout restore is pending.
struct NdR3D2ScopeFacts {
  bool transparent_pending = false;  // ps41 was kept transparent (its scope not seen yet)
  bool at_ps41 = false;              // this scope begins at ps41's command
  bool attaches_g = false;           // the scope attaches d1's surface as depth-stencil
  bool same_view = false;            // ... with d1's view
  bool ops_lossless = false;         // its depth and stencil attachments: d1's view, LOAD, STORE
  bool restore_pending = false;      // ps41's transparent scope was begun: G is in attachment layout
};
struct NdR3D2ScopeAct {
  bool ps41_scope = false;     // ps41's own scope: neither (b) nor (a) is touched
  bool miss = false;           // ps41's scope attaches G, but another view or not LOAD / STORE:
                               // the usual settlement runs (G written inside the window: wrong)
  bool restore_g = false;      // record G -> SHADER_READ_ONLY first (outside any scope)
  bool restore_after = false;  // the restore stays pending for the next scope
};
inline NdR3D2ScopeAct NdR3D2ScopeDecide(const NdR3D2ScopeFacts& f) {
  NdR3D2ScopeAct a;
  // ps41's scope attaching G. Not at ps41 (ps41 dropped before its scope: G untouched) or not
  // attaching G (the target lost its depth-stencil: G untouched): nothing to own, no miss.
  const bool at = f.transparent_pending && f.at_ps41 && f.attaches_g;
  a.ps41_scope = at && f.same_view && f.ops_lossless;
  a.miss = at && !a.ps41_scope;
  // A scope attaching G after ps41's (E or later) moves G itself; any other scope may hold readers
  // of G's view: G must be readable there.
  a.restore_g = f.restore_pending && !f.attaches_g;
  a.restore_after = at;
  return a;
}
