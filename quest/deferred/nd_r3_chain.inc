// The chain items D2, D3, D4. Part of quest/deferred, included by graphics_system.cpp after
// nd_og_oracle.inc (member definitions of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native; nd_la.inc's NdLaBarrier, nd_dual_record.inc's nd_dr:: scratch images
// and nd_r3_clears.inc's NdR3RectContains are reused). The pure planner is nd_r3_chain_plan.h (host
// test tests/nd_r3_plan_tests.cpp); the debts API is nd_r3_common.h.
//
// gta4_quest_nd_chain (bit mask, hot reload, default 0 = today's path everywhere):
//   2 D2  no copy 529 -> 805 at resolve 20: the sampled slot of 805 is served by views of G
//         (the G-buffer depth-stencil surface) from the resolve on; copy-on-write at G's first
//         writer; debt (b) "805 = copy of G" across frames.
//   4 D3  the depth handoff (kRebuildSceneCoverage, d810 <- 805) is the first draw of P11:
//         d810 begins with load-op CLEAR (0, 0x80) and the handoff's own draw; P8 disappears.
//   8 D4  no resolve conversion 526 -> 807 at resolve 16 (exp 0, same RGBA8 format: a byte
//         identity): the sampled slot of 807 is served by the view of I0 = RT0's image at R;
//         the conversion is replayed (copy-on-write) before I0 is first written; debt (d) "807 =
//         I0" across frames; since r3c P7's colour clear of I0 is deferred (debt (e), see "r3c").
// gta4_quest_nd_chain_oracle N: every N-th frame of each applied item its micro-oracle runs
//   (below). The picture of an oracle frame is the new path's.
// Latched once per prepared frame (NdR3ChainPlanFrame, top of PrepareFrameTextures). With the
// cvar 0 and no debt open every hook is one byte / pointer test.
//
// ---- D2 (D2, 5.3 row D2, 7.3 (b)) -----------------------------------------------
// PLAN (prepare walk; descriptors are built there). At resolve 20 X (depth, kCopy candidate:
// destination texture T = 805 D32S8 2D one mip, same format / size as the content surface G,
// no clear flags on X, paged descriptors, T already resolved once so its layout is
// SHADER_READ_ONLY) prepared_texture_views_[T] = {Gv, lifetime}: Gv is a view of G's image
// with T's own view parameters (format, swizzle, aspect of T's view range) and a lifetime of
// its own. Draws prepared after X sample Gv - the same mechanism PlanResolveSwap uses for its
// slot exchange (memoization and lean binding are off for such draws, the prepared-draw caches
// are reset). The rename ends at E = the first later command that writes G (a draw / clear
// attaching G as depth, a resolve of G with a depth clear, a handoff into G) or resolves into
// T again, unless D1 lists it as dropped (g_nd_r3_plan); draws from E on sample T again.
// RECORD. X: the copy is not recorded; G goes to SHADER_READ_ONLY (the copy's source barrier,
// as a sampled image); T's content state is committed exactly as the copy would (same serials,
// so the packed-depth alias refreshes as today); debt (b) opens. Host readers of T inside
// [X, E) take G's views: the packed-depth alias (806, both views) and the depth handoff. At E
// (before it, outside any scope) the debt is paid: the old copy G -> T (full extent, depth and
// the stencil exactly when the old copy copies it) - copy-on-write.
// EXACTNESS. Old: T = copy of G at X (full image, both eyes: the stereo layer repeats the copy
// on the twins), read by draws / host passes in [X, E) and later. New: readers in [X, E) read
// G itself, which no command writes in (X, E) (the plan's scan; D1's dropped writes are not
// recorded), so every texel they read equals T's old texel at the same coordinates, inside and
// outside the eye window, both eyes (the right eye's replay reads the twin of Gv, the twin of
// G); the view parameters and sampler are T's, so the texel -> value conversion is the same.
// Readers from E on read T after the copy recorded right before E = the old copy (G unchanged
// in (X, E)). Across frames: if the rename reaches the frame end, T keeps its previous content
// and debt (b) stays open; NdR3ChainFrameStart pays it (the old copy G -> T, G unchanged since X:
// no recorded command between) before the frame's first command unless the plan proves the
// frame's own rename resolve X' precedes every reader of T and every writer of G / T (then X'
// supersedes it). A host reader of T outside a rename (the prepare-time alias refresh) pays it
// first (observer). The stereo layer's accounting: T's view stays in the draws' quest_sampled_views
// (as today), so T is consumed every frame and the payment copy is never dead-skipped; G is consumed
// as an attachment each frame.
// D1 coupling: D1's dropped writes of G move E past P4 / ps41. D2 is then exact only if D1
// leaves d529 = old d529 at the next X (its debt (a) rule: paid on whole-eye frames after the
// last reader of G "D2 outside the window") - D1's obligation, see the R3 report. D1's list is
// trusted only when D1 can drop: not while eye depth scopes may be foveated
// (quest_stereo::NdDepthScopesMayFoveate: D1a keeps P4 / ps41 then) and not for 150 plans after a
// frame where debt (b) was paid inside the rename by someone else (counted broken). Once a write was
// dropped, a resolve READING G ends the window too (D1 pays debt (a) - a clear of G - before it).
// Resolve clears write the BOUND depth-stencil / render_targets[flags & 7], not the resolve source
// (the plan's scans use those keys); an R3 old-path frame (g_nd_r3.old_path) records the copy as
// today (the rename stays: exact); the copy-on-write payment copies the whole image, so X must be a
// 1:1 whole-image copy (`full`);
// a resolve reading G inside the window gets G back to SHADER_READ_ONLY (NdR3ChainAfterResolve).
//
// ---- D3 (D3, 5.3 row D3, 5.4) ---------------------------------------------------
// PLAN: the handoff H (kRebuildSceneCoverage) and the first later draw P (P11) attaching its
// destination d810 as depth, with nothing in (H, P) attaching d810 or G as depth, resolving
// d810, resolving into the handoff's source texture or clearing G (nd_r3_chain_plan.h
// NdR3PlanHandoff). RECORD at H: the attachment path's checks, descriptor (source view: G's
// under D2), barriers and placement claims run as today, the scope is not begun (pending). At
// P's scope begin (draw path), when P attaches d810's view, has one colour (c812) and gets the
// same stereo treatment as P8 would (SameScopeTreatment of the pending P8 scope and of P's real
// rendering info, re-checked with the real attachments): depth load-op CLEAR 0, stencil
// CLEAR 0x80 (the values RecordDepthSurfaceHandoff uses), no implicit-clear claim (the handoff's
// claims stand, as today), and right after vkCmdBeginRendering the handoff draw: the same
// shaders, stencil state, descriptor, push constant (float24), full viewport / scissor (the
// stereo layer clamps both the same way in P8 and P11) and the injected FSR state of a dynamic
// rendering pipeline; only the pipeline's attachment formats differ (P11's colour with
// colorWriteMask 0, blending off: the colour attachment is not written). Otherwise the pending
// handoff is recorded as today (its own scope) before P's scope - nothing in (H, P) touched d810
// or the sampled source, so the late P8 writes the same values.
// EXACTNESS: d810 before P's first title draw: old = CLEAR(0, 0x80) + handoff draw in P8,
// STORE, then LOAD in P11 (lossless); new = CLEAR(0, 0x80) + the same draw at the start of P11.
// Same fragments (same viewport, scissor, window, rate: P8 and P11 have the same FoveationFor
// status at every VRS level), same inputs (D2: G = old 805), same depth / stencil writes -> same
// d810. ps27 / ps28 do not write depth-stencil, the colour attachment is masked, so P's title draws
// see the same d810 and write the same c812.
// Fallbacks: any other scope attaching d810 that begins while the handoff is pending (P's own
// draw not recorded) gets today's P8 right before it; a resolve clearing d810 (its bound
// depth-stencil) in (H, P) and D2's copy-on-write point in (H, P) refuse the plan; R3 old-path
// frames record P8 as today.
// r3e: "same rate" holds for the LEFT eye only. The right-eye replay of a scope recomputes its
// rate map from the stored VkRenderingInfo at the scope's end; P8 ends inside the function that
// began it (valid), P11 ends commands later (stale attachment pointers, R0): P11's right eye
// (evidently) runs 1x1 while P8's ran coarse, and the handoff's FragDepth follows the shading rate.
// D3 is therefore refused while eye depth scopes may be foveated unless the right eye copies the
// left scope's map (quest_stereo::NdRightFsrFromLeft; refusal "fovea").
//
// ---- D4 (D4, 5.3 row D4) - rename + copy-on-write; P7 deferral NOT implemented ----
// PLAN: resolve 16 R (colour, kConvert with exponent 0, no scale, full extent, one sample,
// destination 807 RGBA8 = content surface format, identity swizzle, no high-precision mirror, no
// clear flags) -> prepared_texture_views_[807] = the RT0 surface's view at R (after the
// planned resolve swaps before it: prepared_surface_views_), as PlanResolveSwap's slot exchange
// does. The rename ends at the first later command writing RT0's image: a draw / clear
// attaching RT0's memory, a resolve of it with a colour clear, a resolve into 807, or a planned
// resolve swap that moves RT0's image (checked in the walk).
// RECORD: R does not record the conversion; RT0 goes SHADER_READ_ONLY (the conversion's own
// source transition); 807's content is committed as the conversion would; debt (d) opens with
// the conversion's arguments and its stereo treatment. Payment = the same RecordResolveConversion
// call (exact by construction), recorded before the first writer (copy-on-write), at the frame
// end when the next frame is predicted to clamp eye scopes differently
// (quest_stereo::NdNextFrameWindowSame), or at the next frame's start (when it observes 807
// before its own R, or does not rename) with the treatment re-checked (SameScopeTreatment;
// mismatch = LOST, counted).
// OUTSIDE THE WINDOW: readers in [R, E) read RT0's texels outside the eye window where the old
// path reads 807's, written by the last whole-eye conversion. They are equal only if RT0's
// image was not written outside the window after that conversion. The guard d4_outside_ok is
// set on a whole-eye frame where the rename reached the frame end (RT0 untouched after R; the
// frame-end payment replays the whole-eye conversion), cleared whenever the rename ends at a
// writer on a whole-eye frame (that writer may write outside the window); D4 applies only while
// it is set. If P7 clears RT0's image (spec's open question), D4 therefore never applies (the
// counters say outside_dirty) - the P7 deferral (debt (e), splitting RecordResolveClears into
// bookkeeping and GPU clear) is left for the next step.
// The guard is tied to RT0's and 807's VkImages (a resolve swap that moves either image invalidates
// it); a whole-eye debt is always paid at its frame end (never superseded by a later windowed
// conversion); a carried debt is superseded only by a frame whose treatment of 807 is the same or
// whole (else paid at start - LOST when the treatment differs); a superseding resolve that did not
// rewrite 807 (preserved) makes the debt LOST, not superseded; the byte identity also needs 1:1
// extents and the same guest sample type of the conversion views (GS), and the skip resets 807's
// lossless-reuse record.
//
// ---- r3c ------------------------
// The D2 / D3 / D4 paragraphs above are the R3 design; r3c changes:
//   * "attaches" = the RECORDER's rule everywhere (NdR3ChainAccess::Of: GetRenderingTargetUsage's
//     depth_stencil_aspects / color_attachment_mask, as ResolveRenderingTarget attaches): D3 chose
//     ps32 / ps31 (d810 bound, depth and stencil off) as P11, their scopes have no depth and every
//     fold failed (fallback 1.00). D2's writer scan uses the same rule (exact: an unattached
//     binding is never written; resolve clears still write the BOUND depth-stencil).
//   * D2 = resolve 20 of G = the depth-stencil D1 plans ps41 on (g_nd_r3_plan this frame), not the
//     first depth kCopy of the frame (that was the shadow map: 1280x1280, mono, skipped by the
//     adaptive shadow update, readers 0, cow = applied); G must have a right-eye twin (both-eye
//     oracle). Without D1's plan D2 is refused (nod1): its window would end at P4 (no saving).
//   * D4 follows I0 (RT0's image at R) through the planned resolve swaps (nd_r3_chain_plan.h
//     NdR3ImageTrack, walk-time: a resolve is finalized at the next walk step, once its swap is
//     known; a frame ending in a resolve is refused, "tail"). P3 moves I0 into T402267A0 (ps41 reads
//     it there), P7 into RT2 and clears it: that clear is DEFERRED (debt (e), NdR3D4DeferClear in
//     RecordResolveClears: the bookkeeping - claim, C2 record - runs as before, no barrier, no
//     scope; I0 stays SHADER_READ_ONLY for the readers of 807). The old outside-the-window guard
//     (d4_outside_ok on RT0's / 807's VkImages, never true: the images rotate every frame) is
//     replaced by a refusal while eye depth scopes may be foveated (NdDepthScopesMayFoveate: at
//     VRS >= 2x2 a coarse fragment of a reader on the window's edge may read outside it; at VRS 0
//     readers sample their own pixel inside their eye window, where 807 = I0 exactly).
//   * debt (e) "the surface holding I0 owes the colour clear V with P7's treatment": discharged by
//     the next frame's first scope attaching that surface (P-2) when its treatment is the same
//     (SameScopeTreatment: equal eye areas, not a dead skip / multiview): its LOAD becomes CLEAR V
//     and no implicit-clear claim (NdR3DebtEScope, T4 convention quest_no_claim_colors). Paid (P7's
//     clear scope replayed through the stereo layer, the treatment re-checked, else LOST) before
//     any other observer: a scope attaching it otherwise or an alias of its memory, a resolve
//     reading it (NdR3DebtTouch), a frame whose first toucher of that memory is not a colour
//     attachment (NdR3DebtEDischargeAt), the command after the expected discharge if it did not
//     happen (e_next), the frame end on a whole-eye frame or before a predicted window change, an
//     item-off / old-path / unplanned frame start. (d) is always paid before (e) (NdR3PayDebts
//     order: the conversion reads I0 before the clear); a discharge of (e) while (d) is still open
//     marks (d)'s source cleared (a later payment of (d) is LOST, not wrong).
//   * debt (d)'s payer converts from whichever surface holds I0 now (found by VkImage); if a
//     texture holds it (an end between P3 and P7), I0 is copied whole into 807 (cow_copy).
//   * a frame ending in a resolve (the frontbuffer resolve) is no longer refused -
//     NdR3TrackTailResolve ends the window at it only when it may touch I0; (e) needs
//     gta4_native_clear_skips_materialization too (else P7's surface may be materialized - I0
//     written - before the deferred clear); (e) is paid at the start of an R3 old-path frame; an (e)
//     of this frame outside the in-window path obeys the frame-end rule; the discharge needs the
//     exact surface (handle) and no alias of its memory in the scope (an alias is materialized from
//     the uncleared I0 before the scope-begin hook); the D4e sample needs e_first's own scope with
//     no draw into the slot (a full kClear of the slot: compared with its value).
// EXACTNESS of (e): old P7 writes V over its eye areas A of I0, nothing reads I0 until P-2 LOADs
// it (the window rules above end the rename / pay first at any other access); new: I0 untouched
// at P7, P-2 CLEARs V over its areas = A (same treatment), outside A neither path writes. Readers
// of 807 between P7 and the frame end read I0 = the old 807 (in the window) as before P7.
//
// ---- r3d D3  --------------------
// Symptom: d3 planned 1.00, applied 0, fallback 1.00 = f_check 150/150, no f_shape /
// f_other_scope / f_treat / f_pipeline, oracle 0 samples, p11.LoadDS and dsdir.x unchanged.
// Every fold / fallback decision of the scope-begin hook is counted, so NdR3D3AtScopeBegin never
// met the planned P11 POINTER while the handoff was pending, and no scope attaching d810 began
// while it was pending (that would be f_other_scope): the pending handoff reached `check` (the
// command after P11's planned run) first, today's P8 was flushed there, and the real P11 scope
// (ps27, c812 + d810, still in the B arm's trace with its LoadDS) began afterwards with nothing
// pending (`if (!h.pending) return false`). So the planned P11 lay before ps27 with its run
// ending before ps27, and the recorder never began a scope for it (dropped before the scope
// begin - target rejected / culled / merged / skipped draws are invisible in the flow dump).
// Contributing: the planner took "attaches d810" by NdR3PlanKey::Same, i.e. also by the EDRAM
// address word, which d810 shares with G, the shadow map and the 128x128 depth copy (0x00010000; the
// D2 r3d analysis): any depth-used draw of those images counted as P11.
// Fix (r3d): (1) the planner identifies attachments by handle (host identity), (2) the fold
// happens in the FIRST scope attaching the handoff's destination image after H, whichever command
// begins it, and (3) `check` is the plan's horizon (nd_r3_chain_plan.h NdR3PlanHandoff: the first
// command that could change d810 or the handoff's inputs; D2's copy-on-write point caps it) - the
// exactness argument is in the planner. A scope attaching the G image the handoff sampled (D2's
// rename open at H) gets today's P8 first. The micro-oracle compares d810 after the folded scope
// (next scope-begin hook) or before the first later draw of d810's image that may write
// depth-stencil. Diagnostics: x_* counters (p11_seen / p11_hook / run_end / open_p11 /
// open_other / g_flush / horizon_end / hooks) and one-shot `d3 plan` (the window H .. horizon:
// index:type:ps:depth handle/address, u = depth used, w = may write) / `d3 rec` lines (decision,
// opener, per-command record flags) - they name the planned P11 the recorder dropped.
//
// ---- MICRO-ORACLES (gta4_quest_nd_chain_oracle N) ------------------------------
// Same-frame dual record, whole image, both eyes (RightEye twins), compared after the slot fence:
//   D2: on a sampled frame the old copy G -> 805 IS recorded at X (debt paid at once) while the
//       rename stays: at E (or the frame end) G and 805 are read back (depth bits, stencil
//       bytes when copied): 0 differences = G unchanged across every reader of the window.
//   D3: on a sampled frame the old P8 is recorded at H into d810, d810 is copied into a scratch
//       d810' (consumed first: lesson of O-M1), and P still folds (CLEAR + draw): at the first
//       command after P's run d810 and d810' are compared (depth bits, stencil bytes).
//   D4: on a sampled frame the conversion IS recorded at R into 807 (debt paid) while the rename
//       stays: at E (or the frame end) I0 (its holder now) and 807 are compared (RGBA8 bytes;
//       win = inside the conversion's per-eye render areas, out = outside, informational).
//   D4e (item d4e, r3c): on a frame whose discharge scope turned I0's LOAD into CLEAR V, at the
//       next command (e_next, the scope has ended) I0 is read back and every texel inside the
//       debt's per-eye areas must be V (old path: P7 cleared V there, P-2 loaded it); outside is
//       not written by either path (loadOp CLEAR only touches renderArea).
// Log (logcat GTA4ND): nd-r3-oracle item=d2|d3|d4 f=<frame> eye=L|R px=.. full_diff=..
//   win_diff=.. out_diff=.. depth_diff=.. st_diff=.. first=x,y:A/B
// Counters every 150 frames: nd-r3/chain: n=.. chain=0x.. d2=.. d3=.. d4=.. debts=open:..,
//   b=paid(start/observer/writer/end/release):..,superseded:..,lost:.. d=..
//
// HOOKS (graphics_system.cpp, every one behind nd_r3_chain_frame_ / nd_r3_chain_walk_ /
// g_nd_r3_debts.open):
//   * PrepareFrameTextures: NdR3ChainPlanFrame before the walk, NdR3ChainWalk at the top of each
//     walk step (true: reset the prepared-draw caches as after a planned swap);
//   * RecordNativeFrame: NdR3ChainFrameStart after NdR3Latch; per command (after the command
//     pointer is final): NdR3ChainDue -> end the scope, NdR3ChainBeforeCommand; after the loop
//     (outside scopes): NdR3ChainEndFrame;
//   * RecordResolve: NdR3D2AtResolve before the kCopy barriers, NdR3D4AtResolve before the
//     kConvert calls;
//   * RecordPackedDepthAlias / RecordDepthSurfaceHandoff: NdR3D2SampledView (G's views in a
//     rename, else the observer payment), NdR3D3Defer / NdR3D3AfterOldHandoff;
//   * draw path scope begin: NdR3D3AtScopeBegin (load ops, claims) before vkCmdBeginRendering,
//     NdR3D3Draw right after it;
//   * CompleteNativeFrameSlot: NdR3ChainOnSlotCompleted; teardown: NdR3ChainRelease.

#include "deferred/nd_r3_common.h"
#include "deferred/nd_r3_chain_plan.h"

// gta4_quest_nd_chain is defined once in nd_r3_plan.inc (R3, included before this file).
REXCVAR_DEFINE_UINT32(gta4_quest_nd_chain_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R3 micro-oracles of D2 / D3 / D4: every N-th frame an applied "
                      "item also records the old producer (D2 copy, D3 P8 into a scratch, D4 "
                      "conversion) and compares it with what the new path's readers see, whole "
                      "image, both eyes (logcat GTA4ND nd-r3-oracle). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_chain_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "S9 negative control of the D4 micro-oracle (with gta4_quest_nd_chain_oracle): on a D4 "
                      "oracle frame P7's clear of I0 is not deferred and the compare runs right after P7 - it must "
                      "report differences (verdict=CONTROL_OK). The picture stays the oracle frame's. 0 = off")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Counter slots per item (logged as name:per-frame).
enum : uint32_t {
  kNdR3ChPlanned = 0, kNdR3ChApplied, kNdR3ChCow, kNdR3ChFrameEnd, kNdR3ChReaders,
  kNdR3ChSampled, kNdR3ChBroken, kNdR3ChRefused, kNdR3ChFallback, kNdR3ChOutsideDirty,
  kNdR3ChSlots
};
constexpr const char* kNdR3ChNames[kNdR3ChSlots] = {
    "planned", "applied", "cow", "frame_end", "readers", "sampled", "broken", "refused",
    "fallback", "fovea"};
constexpr uint32_t kNdR3ChItems = 4;  // 0 D2, 1 D3, 2 D4, 3 D4e (oracle samples only)
constexpr const char* kNdR3ChItemNames[kNdR3ChItems] = {"d2", "d3", "d4", "d4e"};
// Refusal reasons (first one wins), logged as r<reason>:<count>.
enum : uint32_t {
  kNdR3RefOk = 0, kNdR3RefBackend, kNdR3RefDiagnostic, kNdR3RefSurface, kNdR3RefTexture,
  kNdR3RefFormat, kNdR3RefLayout, kNdR3RefClearFlags, kNdR3RefView, kNdR3RefFovea,
  kNdR3RefHandoffPlan, kNdR3RefNoD1, kNdR3RefMono, kNdR3RefTail, kNdR3RefCount
};
constexpr const char* kNdR3RefNames[kNdR3RefCount] = {
    "ok", "backend", "diag", "surface", "texture", "format", "layout", "clear", "view",
    "fovea", "plan", "nod1", "mono", "tail"};
// r3c: where a D3 fallback (today's P8, late or in place) came from (logged f_<name>:<count>).
enum : uint32_t {
  kNdR3D3FbDead = 0, kNdR3D3FbMultiview, kNdR3D3FbOldPath, kNdR3D3FbOtherScope, kNdR3D3FbShape,
  kNdR3D3FbTreatment, kNdR3D3FbPipeline, kNdR3D3FbCheck, kNdR3D3FbFrameEnd, kNdR3D3FbCount
};
constexpr const char* kNdR3D3FbNames[kNdR3D3FbCount] = {
    "dead", "mv", "old", "other_scope", "shape", "treat", "pipeline", "check", "frame_end"};
// r3d: (f_check now = still pending at the plan's HORIZON, not at the end of P11's run.)
constexpr uint32_t kNdR3D3Folded = kNdR3D3FbCount;  // Handoff::decision of a folded frame
// r3d D3 record diagnostics (logged per frame after d3's slots, x_<name>:<per frame>):
//   p11_seen   the record loop reached the planned P11 (NdR3ChainDue) with the handoff pending;
//   p11_hook   the scope-begin hook ran for the planned P11 (it began a scope);
//   run_end    the end of P11's planned run was reached still pending (r3c flushed there: f_check);
//   open_p11 / open_other  the fold / fallback was decided at P11's scope / another command's;
//   g_flush    today's P8 before a scope attaching the G image the handoff sampled;
//   horizon_end  the plan's horizon is the frame end;  hooks  hook calls while pending;
//   stop       today's P8 at a later horizon-rule command / D2's copy-on-write point
//              than the planned horizon (the planned one was skipped by the record loop).
enum : uint32_t {
  kNdR3D3xP11Seen = 0, kNdR3D3xP11Hook, kNdR3D3xRunEnd, kNdR3D3xOpenP11, kNdR3D3xOpenOther,
  kNdR3D3xGFlush, kNdR3D3xHorizonEnd, kNdR3D3xHooks, kNdR3D3xStop, kNdR3D3xCount
};
constexpr const char* kNdR3D3xNames[kNdR3D3xCount] = {
    "p11_seen", "p11_hook", "run_end", "open_p11", "open_other", "g_flush", "horizon_end", "hooks",
    "stop"};
constexpr size_t kNdR3D3LogWindow = 48;
constexpr uint32_t kNdR3WindowLogEvery = 150;  // Plans between two d2 / d4 plan lines (after 4)
// r3d: a draw with this fixed-function state may write its depth-stencil attachment (depth
// writes with the test on, or stencil writes on a face it uses; Xenos StencilOp kKeep = 0).
template <typename Fixed>
bool NdR3D3WritesDs(const Fixed& f) {
  return (f.depth_enable && f.depth_write_enable) ||
         (f.stencil_enable &&
          ((f.stencil_write_mask && (f.stencil_pass || f.stencil_fail || f.stencil_depth_fail)) ||
           (f.two_sided_stencil && f.back_stencil_write_mask &&
            (f.ccw_stencil_pass || f.ccw_stencil_fail || f.ccw_stencil_depth_fail))));
}
// r3c: D4 / debt (e) counters (logged per frame after d4's slots, e_<name>:<per frame>).
enum : uint32_t {
  kNdR3D4xEPlanned = 0, kNdR3D4xEDeferred, kNdR3D4xEDischarged, kNdR3D4xEPaid, kNdR3D4xEBroken,
  kNdR3D4xCowCopy, kNdR3D4xDSourceCleared,
  // Colour resolves of the D4 shape the plan skipped (before its pick): a copy in RecordResolve (not a
  // conversion) / a mono image (nd_r3_chain_plan.h NdR3D4Classify).
  kNdR3D4xCCopy, kNdR3D4xCMono, kNdR3D4xCount
};
constexpr const char* kNdR3D4xNames[kNdR3D4xCount] = {
    "e_planned", "e_deferred", "e_discharged", "e_paid", "e_broken", "cow_copy", "d_src_cleared",
    "c_copy", "c_mono"};
}  // namespace

// Arguments of a skipped RecordResolveConversion (D4), replayed by the debt payment.
struct Gta4NativeGraphicsSystem::NdR3RcArgs {
  uint32_t level = 0;
  int32_t source_left = 0, source_top = 0;
  uint32_t source_width = 0, source_height = 0;
  int32_t destination_x = 0, destination_y = 0;
  uint32_t destination_width = 0, destination_height = 0;
  GuestSurfaceView source_view{}, requested_view{};
  xenos::CopySampleSelect sample_select{};
  int32_t exponent = 0;
};

struct Gta4NativeGraphicsSystem::NdR3ChainState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  uint32_t chain = 0;                // latched cvar bits (D2 | D3 | D4)
  uint32_t chain_cvar = 0;           // the whole latched cvar (D1 included; logged)
  uint32_t oracle = 0;               // latched gta4_quest_nd_chain_oracle
  uint32_t plan_frame = UINT32_MAX;  // the frame the plan below belongs to
  uint64_t frames = 0, oracle_counter[kNdR3ChItems] = {};
  uint32_t report_frames = 0;
  uint64_t counters[kNdR3ChItems][kNdR3ChSlots] = {};
  uint64_t refused[kNdR3ChItems][kNdR3RefCount] = {};
  // A rename (D2: [0], D4: [1]).
  struct Rename {
    // plan
    bool planned = false, active = false, ended = false;
    const NativeCommand* start = nullptr;  // the resolve
    quest_ndp::NdpId end = nullptr;    // copy-on-write point (nullptr: frame end)
    NativeTextureImage* texture = nullptr;
    NativeSurfaceImage* surface = nullptr;
    uint64_t texture_generation = 0;
    VkImage image = VK_NULL_HANDLE;        // the source's VkImage expected at the resolve
    VkImageView view = VK_NULL_HANDLE;     // the view the readers sample
    uint64_t lifetime = 0;
    NdR3PlanKey key{};
    size_t swaps_seen = 0;                 // D4 walk: planned swaps already checked
    bool observe = false;                  // (r3c: never set; kept for the unrename signature)
    bool sample = false;                   // micro-oracle frame for this item
    // record
    bool in_window = false;                // between the resolve and the end (record)
    bool skipped = false;                  // the copy / conversion was not recorded (debt)
    bool whole = false;                    // the rename's resolve ran on a whole-eye treatment
  } d2, d4;
  // D2's views of G (owned), recreated when G's image or T's view parameters change.
  struct GViews {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkComponentMapping components{};
    VkImageAspectFlags aspect = 0;
    VkImageView depth = VK_NULL_HANDLE, stencil = VK_NULL_HANDLE;
    uint64_t lifetime = 0;
  } gviews;
  std::vector<std::pair<uint64_t, VkImageView>> retired_views;  // (frames counter, view)
  // Debt (b): what the payment copies.
  struct DebtB {
    NativeSurfaceImage* g = nullptr;
    VkImage g_image = VK_NULL_HANDLE;
    uint64_t g_lifetime = 0;
    NativeTextureImage* t = nullptr;
    uint64_t t_generation = 0;
    VkImage t_image = VK_NULL_HANDLE;
    bool stencil = false;
  } debt_b;
  // Debt (d): the skipped conversion. s = RT0's surface at R; the source image is s_image = I0,
  // wherever it is now (r3c: the payer looks it up by VkImage, NdR3D4Holder).
  struct DebtD {
    NativeSurfaceImage* s = nullptr;
    VkImage s_image = VK_NULL_HANDLE;
    uint64_t s_lifetime = 0;
    NativeTextureImage* t = nullptr;
    uint64_t t_generation = 0;
    VkImage t_image = VK_NULL_HANDLE;
    quest_stereo::ScopeTreatment treatment{};
    bool source_cleared = false;  // (e) was discharged while (d) stayed open: I0 is V now
  } debt_d;
  // Debt (e) (r3c): P7's colour clear of I0, deferred.
  struct DebtE {
    NativeSurfaceImage* surface = nullptr;  // the surface holding I0 at P7 (RT2)
    VkImage image = VK_NULL_HANDLE;         // I0
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    VkClearColorValue value{};
    quest_stereo::ScopeTreatment treatment{};
    NdR3PlanKey key{};                      // the surface's guest memory
    uint32_t frame = 0;
  } debt_e;
  NdR3RcArgs rc{};
  bool pay_b_at_start = false, pay_d_at_start = false;  // this plan's debt decisions
  // Debt (e) decisions of this plan: paid at the frame start, or expected to be discharged by the
  // scope of e_first; e_next = the command after it (the debt is paid there if still open).
  bool pay_e_at_start = false;
  const NativeCommand* e_first = nullptr;
  quest_ndp::NdpId e_next = nullptr;
  bool e_sample = false;       // D4e oracle at e_next (discharged this frame)
  bool e_discharged = false;   // this frame's e_first scope discharged the debt
  quest_stereo::ScopeTreatment e_sample_treatment{};
  VkClearColorValue e_sample_value{};
  // D2: plans left to make without relying on D1's dropped writes (after D1 kept a write it had
  // listed: debt (b) paid inside the rename = a broken frame; see NdR3ChainPay).
  uint32_t d2_distrust = 0;
  // D4 walk (r3c): I0's holder through the planned swaps.
  NdR3ImageTrack d4_track{};
  bool d4_e_ok = false;                       // the plan allows deferring P7's clear (debt (e))
  const NativeCommand* d4_prev = nullptr;     // previous walk command if a resolve (finalized next)
  size_t d4_prev_index = 0;
  const NativeCommand* d4_e_cmd = nullptr;    // P7 (its colour clear of I0 is deferred)
  size_t walk_index = 0;                      // index of the walk's current command
  quest_ndp::NdpId walk_last = nullptr;   // the frame's last command (tail rule)
  const NativeCommand* e_cur = nullptr;       // record: the command NdR3ChainDue saw last
  size_t d4_r_index = SIZE_MAX;
  // The negative control of this plan (gta4_quest_nd_chain_oracle_neg on a D4 oracle frame) and its compare
  // point (the window-end resolve, compared after it is recorded); one-shot `d4 pick` lines.
  bool d4_neg = false;
  const NativeCommand* d4_neg_after = nullptr;
  uint32_t d4_pick_logs = 0;
  uint64_t d4_pick_key = 0;
  std::array<uint64_t, kNdR3D4xCount> d4x{};  // counters
  std::array<uint64_t, kNdR3D3FbCount> d3_fallback{};
  uint32_t d3_shape_logs = 0;
  // One-shot diagnostics (logged on the first planned frames and on a change).
  struct WindowLog {
    size_t start = SIZE_MAX, end = SIZE_MAX, e = SIZE_MAX;
    uint32_t kind = UINT32_MAX;
    uint32_t count = 0;
    // B1 D2-3 (gta4_quest_nd_hooks 8): the key is the window's shape (end / e relative to the start, kind,
    // readers); after 4 lines at most one per kNdR3WindowLogEvery plans, `suppressed` changes skipped.
    uint32_t readers = UINT32_MAX;
    uint32_t since = 0, suppressed = 0;
  } d2_log, d4_log;
  // B (nd_cmd_lite.inc): a plan over the records keeps the inputs / results the self-check re-runs over the
  // old access (frame = the plan's frame).
  struct LiteChk {
    uint32_t frame = UINT32_MAX;
    bool d2 = false;  // the D2 window scan ran
    size_t d2_start = SIZE_MAX;
    uint64_t d2_generation = 0;
    NdR3PlanKey d2_source{};
    bool d1_trusted = false, r4_p4 = false, p4_ownable = false;
    NdR3RenameScan d2_scan{};
    bool d3 = false;  // D3's handoff plan ran
    size_t d3_h = SIZE_MAX;
    NdR3PlanKey d3_g{};
    NdR3HandoffPlan d3_plan{};
  } lite_chk;
  // D3.
  struct Handoff {
    bool planned = false;
    const NativeCommand* h = nullptr;
    quest_ndp::NdpId p11 = nullptr;
    quest_ndp::NdpId check = nullptr;
    bool pending = false, armed = false, folded = false, sample = false, compare_due = false;
    NativeSurfaceImage* destination = nullptr;
    VkImageView destination_view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    uint32_t width = 0, height = 0;
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t float24 = 0;
    VkPipeline pipeline = VK_NULL_HANDLE;  // the P11 variant chosen at the scope begin
    quest_stereo::ScopeTreatment treatment{};
    // r3d: `check` above is the plan's HORIZON (late P8 when still pending there); `run_end` the
    // first command after the planned P11's run (r3c's check, diagnostics only); `g_surface` the
    // G image the handoff descriptor sampled (D2 rename open at H): a scope attaching it before
    // the fold gets today's P8 first. The oracle compares after the folded scope, before any
    // draw of d810's handle that may write depth-stencil (NdR3ChainDue).
    quest_ndp::NdpId run_end = nullptr;
    NativeSurfaceImage* g_surface = nullptr;
    uint32_t dst_handle = 0;  // the handoff destination's guest handle (its image's draws)
    // the horizon rule's keys (nd_r3_chain_plan.h NdR3HandoffStop): every command satisfying
    // it is a record-side flush / compare point, not only the planned horizon - a horizon
    // command the record loop skips before NdR3ChainDue (culling, lazy resolves, the shadow
    // window) must not let the handoff run past the next one.
    NdR3HandoffStopKeys stop_keys{};
    const NativeCommand* stop_at = nullptr;  // NdR3ChainDue -> NdR3ChainBeforeCommand
    // r3d record diagnostics of this frame.
    const NativeCommand* opener = nullptr;  // the command whose scope decided (fold / fallback)
    bool p11_seen = false, p11_hook = false, run_end_pending = false, log = false;
    uint32_t hooks_pending = 0, decision = UINT32_MAX;  // decision: kNdR3D3Fb* or kNdR3D3Folded
    size_t h_index = SIZE_MAX, p11_index = SIZE_MAX, run_end_index = SIZE_MAX,
           horizon_index = SIZE_MAX, ds_writer_index = SIZE_MAX;
  } d3;
  // r3d: D3 one-shot diagnostics - the plan window (H .. horizon, at most kNdR3D3LogWindow
  // commands) with per-command record flags (1 seen by the record loop's NdR3ChainDue, 2 a
  // scope-begin hook ran for it, 4 that scope attached the handoff's destination, 8 pending then).
  std::vector<const NativeCommand*> d3_window;
  std::vector<uint8_t> d3_window_flags;
  uint32_t d3_logs = 0;
  size_t d3_log_p11 = SIZE_MAX, d3_log_horizon = SIZE_MAX, d3_log_run_end = SIZE_MAX;
  uint32_t d3_log_decision = UINT32_MAX;
  std::array<uint64_t, kNdR3D3xCount> d3x{};  // r3d counters
  struct D3Pipeline {
    VkFormat color = VK_FORMAT_UNDEFINED, depth = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkPipeline pipeline = VK_NULL_HANDLE;  // (r3c: VK_NULL_HANDLE = creation failed, cached)
  };
  std::vector<D3Pipeline> d3_pipelines;
  nd_dr::Image d3_scratch{};
  bool d3_scratch_failed = false;
  // Readback compare (one pending at a time).
  struct Compare {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0;
    bool coherent = false, failed = false, pending = false;
    uint32_t slot = 0, frame = 0, item = 0;
    uint64_t latch = 0;
    uint32_t width = 0, height = 0, eyes = 0;
    VkRect2D win[2] = {};
    bool win_valid = false;
    bool constant = false;        // r3c (D4e): A inside `win` against `constant_bytes`, no B
    bool neg = false;             // D4's negative control (differences required)
    std::array<uint8_t, 4> constant_bytes{};
    struct Part {
      VkDeviceSize offset = 0;
      uint32_t eye = 0, which = 0, texel = 0;
      VkImageAspectFlags aspect = 0;
    };
    std::array<Part, 8> parts{};
    uint32_t part_count = 0;
  } cmp;
  uint32_t slot = 0;
  uint64_t latch = 0;
};

// The abstract view of the prepare walk's commands for nd_r3_chain_plan.h.
struct Gta4NativeGraphicsSystem::NdR3ChainAccess {
  const std::vector<NativeCommand*>* commands = nullptr;
  const Gta4NativeGraphicsSystem* gs = nullptr;  // the recorder's attachment rule (r3c)
  // B (nd_cmd_lite.h): this frame's records (null: the commands). The record of command i rebuilt with
  // Of()'s gating and defaults; a record naming another command falls back to Of() for it.
  const NdLiteView* lite = nullptr;
  size_t size() const { return commands ? commands->size() : 0; }
  int draw_read(size_t i, uint64_t generation, const NdR3PlanKey* source, bool depth) const {
    if (!lite || lite->Rec(i).cmd != (*commands)[i]) return -1;  // at() owns fallback accounting
    return NdLiteDrawRead(*lite, i, generation, source, depth);
  }
  NdR3PlanCmd at(size_t i) const {
    const NativeCommand* c = (*commands)[i];
    if (lite) return NdLiteAtR3(*lite, i, c, [&] { return Of(*c); });
    return Of(*c);
  }
  static NdR3PlanKey Key(const SurfaceDescriptor& d) {
    NdR3PlanKey k;
    k.handle = d.handle;
    k.address = d.address;
    // r3d: the guest placement (DecodeGuestSurfaceView's inputs) for NdR3PlanKey::SamePlacement.
    k.base = d.base;
    k.width = d.width;
    k.height = d.height;
    k.placement = true;
    return k;
  }
  NdR3PlanCmd Of(const NativeCommand& c) const {
    NdR3PlanCmd out;
    const auto key = [](const SurfaceDescriptor& d) { return Key(d); };
    switch (c.type) {
      case CommandType::kDrawPrimitive:
      case CommandType::kDrawPrimitiveUp:
      case CommandType::kDrawIndexedPrimitive:
      case CommandType::kClear:
        out.kind = c.type == CommandType::kClear ? NdR3PlanKind::kClear : NdR3PlanKind::kDraw;
        if (c.pipeline_state) {
          out.depth = key(c.pipeline_state->depth_stencil);
          for (uint32_t s = 0; s < 4 && s < kRenderTargetCount; ++s)
            out.color[s] = key(c.pipeline_state->render_targets[s]);
          // What ResolveRenderingTarget attaches (r3c): bound AND used.
          if (gs && (out.kind == NdR3PlanKind::kDraw || c.bytes.size() >= sizeof(ClearCommand))) {
            const NativeAttachmentUsage usage = gs->GetRenderingTargetUsage(c);
            out.depth_used = usage.depth_stencil_aspects != 0;
            out.color_used = uint8_t(usage.color_attachment_mask & 0xFu);
          }
        }
        // r3d (D3 oracle point): may write its depth-stencil (Xenos StencilOp kKeep = 0). A clear
        // writes it when it attaches it.
        out.ds_write = out.kind == NdR3PlanKind::kClear ? out.depth_used
                                                         : NdR3D3WritesDs(c.fixed_function_state);
        if (out.kind == NdR3PlanKind::kDraw) {
          for (uint32_t s = 0; s < c.textures.size(); ++s) {
            if (!(c.used_texture_mask & (1u << s)) || !c.textures[s]) continue;
            if (out.sampled_count < kNdR3PlanMaxSampled)
              out.sampled[out.sampled_count++] = c.textures[s]->generation;
          }
          if (c.temporal_scene_binding && c.temporal_scene_binding->source &&
              out.sampled_count < kNdR3PlanMaxSampled)
            out.sampled[out.sampled_count++] = c.temporal_scene_binding->source->generation;
        }
        break;
      case CommandType::kResolve:
        out.kind = NdR3PlanKind::kResolve;
        if (c.bytes.size() >= sizeof(ResolveCommand)) {
          ResolveCommand r;
          std::memcpy(&r, c.bytes.data(), sizeof(r));
          out.source = key(r.source);
          out.resolve_flags = r.flags;
          // The surfaces the resolve's clears write (RecordResolveClears): the depth clear the
          // bound depth-stencil, the colour clear render_targets[flags & 7] (else the source).
          const uint32_t index = r.flags & 7u;
          if (c.pipeline_state) {
            out.clear_depth = key(c.pipeline_state->depth_stencil);
            out.clear_color = index < kRenderTargetCount
                                  ? key(c.pipeline_state->render_targets[index])
                                  : out.source;
          } else {
            out.clear_color = out.source;  // (a depth clear without a bound depth fails)
          }
        }
        out.destination = c.resolve_destination ? c.resolve_destination->generation : 0;
        break;
      case CommandType::kDepthSurfaceHandoff:
        out.kind = NdR3PlanKind::kHandoff;
        if (c.bytes.size() >= sizeof(DepthSurfaceHandoffCommand)) {
          DepthSurfaceHandoffCommand h;
          std::memcpy(&h, c.bytes.data(), sizeof(h));
          out.handoff_destination = key(h.destination);
          out.rebuild = h.stencil_policy == ForwardStencilHandoffPolicy::kRebuildSceneCoverage;
        }
        out.handoff_source = c.depth_handoff_source ? c.depth_handoff_source->generation : 0;
        break;
      default:
        break;
    }
    return out;
  }
};

// ---------------------------------------------------------------------------- plan ----
void Gta4NativeGraphicsSystem::NdR3ChainPlanFrame(const std::vector<NativeCommand*>& commands,
                                                 uint32_t submitted_frame) {
  nd_r3_chain_walk_ = false;
  // (D5, nd_d5.inc: bit 16 keeps the chain state alive - D5 reads D2's G views and the record flag)
  const uint32_t chain =
      REXCVAR_GET(gta4_quest_nd_chain) & (kNdR3ChainD2 | kNdR3ChainD3 | kNdR3ChainD4 | kNdR3ChainD5);
  if (!chain && !nd_r3_chain_) return;
  if (!nd_r3_chain_) nd_r3_chain_ = std::make_shared<NdR3ChainState>();
  NdR3ChainState& s = *nd_r3_chain_;
  s.device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
  s.chain = chain;
  s.chain_cvar = REXCVAR_GET(gta4_quest_nd_chain);
  s.oracle = REXCVAR_GET(gta4_quest_nd_chain_oracle);
  s.plan_frame = submitted_frame;
  // Views retired 8 plans ago are out of flight (2 frame slots).
  ++s.frames;
  if (s.device) {
    const auto& dfn = s.device->functions();
    std::erase_if(s.retired_views, [&](const std::pair<uint64_t, VkImageView>& r) {
      if (s.frames - r.first < 8) return false;
      dfn.vkDestroyImageView(s.device->device(), r.second, nullptr);
      return true;
    });
  }
  for (NdR3ChainState::Rename* r : {&s.d2, &s.d4}) {
    const bool keep_debt = r->skipped;  // record state of the previous frame is gone below
    (void)keep_debt;
    NdR3ChainState::Rename fresh;
    fresh.swaps_seen = 0;
    *r = fresh;
  }
  s.d3 = {};
  s.d4_track = NdR3ImageTrack{};
  s.d4_e_ok = false;
  s.d4_prev = nullptr;
  s.d4_e_cmd = nullptr;
  s.walk_index = 0;
  s.walk_last = commands.empty() ? nullptr : Id(commands, commands.size() - 1);
  s.e_cur = nullptr;
  s.d4_r_index = SIZE_MAX;
  s.d4_neg = false;
  s.d4_neg_after = nullptr;
  s.e_first = nullptr, s.e_next = nullptr;
  s.e_sample = s.e_discharged = false;
  // B (nd_cmd_lite.inc): the scans below read this frame's records when the recorder accepted them.
  const NdLiteView* const lite = nd_lite_view_;
  const NdR3ChainAccess access{&commands, this, lite};
  s.lite_chk = {};
  if (lite) s.lite_chk.frame = submitted_frame;
  // Debts open from the previous frame: paid at this frame's start unless the frame's first
  // resolve into the texture supersedes them before any reader (nd_r3_chain_plan.h). Decided
  // whatever the cvar says now (turning an item off pays its debt the same way).
  s.pay_b_at_start = NdR3DebtOpen(kNdR3DebtB) && NdR3DebtNeedsPayAtStart(access, s.debt_b.t_generation);
  s.pay_d_at_start = NdR3DebtOpen(kNdR3DebtD) && NdR3DebtNeedsPayAtStart(access, s.debt_d.t_generation);
  // Debt (e) (r3c): discharged by the frame's first scope attaching I0's surface when that is the
  // first command touching its memory (as a colour attachment); else paid at the start. (d) is
  // paid with it (its conversion reads I0 before the clear).
  s.pay_e_at_start = false;
  if (NdR3DebtOpen(kNdR3DebtE)) {
    const size_t at = NdR3DebtEDischargeAt(access, s.debt_e.key);
    if (at == SIZE_MAX) {
      s.pay_e_at_start = true;
      if (NdR3DebtOpen(kNdR3DebtD)) s.pay_d_at_start = true;
    } else {
      s.e_first = View(commands, at);
      s.e_next = at + 1 < commands.size() ? Id(commands, at + 1) : nullptr;
      s.e_sample = s.oracle && ++s.oracle_counter[3] % s.oracle == 0;
    }
  }
  if (!chain) return;
  const bool paged = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed &&
                     native_descriptor_paging_;
  const bool diagnostic = ShouldLogDiagnosticFrame(submitted_frame) ||
                          CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeProbes);
  const auto refuse = [&](uint32_t item, uint32_t reason) {
    ++s.counters[item][kNdR3ChRefused];
    ++s.refused[item][reason < kNdR3RefCount ? reason : 0];
  };
  const auto oracle_due = [&](uint32_t item) {
    return s.oracle && ++s.oracle_counter[item] % s.oracle == 0;
  };
  if (s.d2_distrust) --s.d2_distrust;
  // r3c: D2's G = the depth-stencil D1 plans ps41 on (this frame's D1 plan, nd_r3_plan.inc:
  // NdR3PlanPrepare runs right before this). Without it D2 is refused (no saving possible: the
  // rename would end at P4).
  NdR3PlanKey d2_g{};
  if ((chain & kNdR3ChainD2) && g_nd_r3_plan.frame == submitted_frame && nd_r3_plan_ &&
      nd_r3_plan_->ps41 && nd_r3_plan_->ps41->pipeline_state)
    d2_g = NdR3ChainAccess::Key(nd_r3_plan_->ps41->pipeline_state->depth_stencil);
  if ((chain & kNdR3ChainD2) && !d2_g.Valid()) {
    ++s.counters[0][kNdR3ChPlanned];
    refuse(0, kNdR3RefNoD1);
  }
  // D4 (r3c): the walk finalizes a resolve at the next step (its swap is known then).
  // The frame's last command (the frontbuffer resolve, A11) is finalized conservatively by
  // NdR3TrackTailResolve instead of refusing the frame (kNdR3RefTail is no longer counted).
  // --- D2: resolve 20 of G; D4: the first matching colour resolve of the frame.
  // (B: over the records' resolve list - the frame's resolves in order; the body skips every other type.)
  const std::vector<uint32_t>* const lite_resolves = lite ? &lite->f->resolves : nullptr;
  const size_t resolve_scan = lite_resolves ? lite_resolves->size() : commands.size();
  // D4's skipped non-candidates before its pick (one-shot `d4 pick` line) and why the pick converts.
  uint32_t d4_skipped_copy = 0, d4_skipped_mono = 0, d4_why = 0, d4_guest_samples = 0;
  // D4 considers only the FIRST classified candidate of the frame. A refusal below (surface, format, rect, layout,
  // view, fovea, ...) must not let a later eye conversion (another guest-MSAA resolve) become D4 under RT0 / P7's
  // assumptions (NdR3D4Pick: the first candidate).
  bool d4_seen = false;
  for (size_t ri = 0; ri < resolve_scan; ++ri) {
    const size_t i = lite_resolves ? size_t((*lite_resolves)[ri]) : ri;
    NativeCommand& command = *Cmd(commands, i);
    if (command.type != CommandType::kResolve || !command.resolve_destination ||
        command.bytes.size() < sizeof(ResolveCommand))
      continue;
    ResolveCommand resolve;
    std::memcpy(&resolve, command.bytes.data(), sizeof(resolve));
    const uint32_t flags = NormalizeResolveSampleFlags(resolve.flags, resolve.source.sample_type);
    const bool depth = (flags & 7u) == 4u;
    const uint32_t item = depth ? 0u : 2u;
    if (depth ? (!(chain & kNdR3ChainD2) || s.d2.planned) : (!(chain & kNdR3ChainD4) || s.d4.planned))
      continue;
    // r3c: D2 only renames the resolve OF G (NdR3D2Candidate: not the shadow map's). r3d: by the
    // recorder's identity (same handle or same placement), not the EDRAM address word - the
    // shadow map and the 128x128 depth copy share G's (base 0, D24FS8): planned 3, r_mono 2.
    if (depth && !NdR3ChainAccess::Key(resolve.source).MayBeImageOf(d2_g)) continue;
    const auto texture_entry = native_texture_images_.find(command.resolve_destination->generation);
    if (texture_entry == native_texture_images_.end() || !texture_entry->second) continue;
    NativeTextureImage& texture = *texture_entry->second;
    // Candidate shapes only (other resolves of the frame are not refusals).
    if (depth) {
      if (texture.aspect != (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) ||
          !texture.source || texture.is_reflection)
        continue;
    } else {
      if (texture.aspect != VK_IMAGE_ASPECT_COLOR_BIT || texture.format != VK_FORMAT_R8G8B8A8_UNORM ||
          !texture.source || texture.is_reflection || resolve.parameters_valid ||
          NativeResolveExponent(flags) != 0)
        continue;
    }
    // S9 (nd_r3_chain_plan.h NdR3D4Classify): D4 renames only a resolve the recorder CONVERTS (its hook is in
    // RecordResolve's kConvert branch) - the content image as RecordResolve selects it (the placement owner's
    // unless the surface is a reflection), the requested guest view's samples - and only an eye image. m26 r3d
    // planned a water-texture kCopy here every frame (broken 1.00: the hook never ran).
    NativeSurfaceImage* d4_content = nullptr;
    if (!depth) {
      if (d4_seen) continue;
      NativeSurfaceImage* own = GetOrCreateSurfaceImage(resolve.source, false,
                                                        VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
      NativeSurfaceImage* content = own;
      if (!(own && own->is_reflection))
        if (const NativePlacementOwner* owner = FindPlacementOwner(resolve.source, false)) content = owner->image;
      GuestSurfaceView requested{};
      // (RecordResolve: content unavailable / undecodable guest view - not a conversion.)
      if (!content || !DecodeGuestSurfaceView(resolve.source, false, requested)) continue;
      NdR3D4Resolve shape;
      shape.shape = true;
      shape.content_other = content != own;
      shape.content_msaa = content->samples != VK_SAMPLE_COUNT_1_BIT;
      shape.guest_msaa = requested.msaa_samples != xenos::MsaaSamples::k1X;
      shape.right_eye = content->resource.image && quest_stereo::RightEye(content->resource.image);
      const uint32_t kind = NdR3D4Classify(shape);
      if (kind == kNdR3D4NotConvert) { ++s.d4x[kNdR3D4xCCopy]; ++d4_skipped_copy; continue; }
      if (kind == kNdR3D4NotEye) { ++s.d4x[kNdR3D4xCMono]; ++d4_skipped_mono; continue; }
      d4_content = content;
      d4_seen = true;
      d4_why = (shape.content_other ? 1u : 0u) | (shape.content_msaa ? 2u : 0u) | (shape.guest_msaa ? 4u : 0u);
      d4_guest_samples = uint32_t(requested.msaa_samples);
    }
    ++s.counters[item][kNdR3ChPlanned];
    if (!paged) { refuse(item, kNdR3RefBackend); continue; }
    if (diagnostic) { refuse(item, kNdR3RefDiagnostic); continue; }
    if (flags & (kNdR3ResolveClearColor | kNdR3ResolveClearDepth)) {
      refuse(item, kNdR3RefClearFlags);
      continue;
    }
    if (resolve.destination_level || resolve.destination_slice_or_face ||
        (resolve.destination_point_valid &&
         (resolve.destination_point.x || resolve.destination_point.y))) {
      refuse(item, kNdR3RefTexture);
      continue;
    }
    NativeSurfaceImage* surface = GetOrCreateSurfaceImage(resolve.source, depth,
                                                          VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    if (const NativePlacementOwner* owner = FindPlacementOwner(resolve.source, depth))
      if (owner->image) surface = owner->image;
    if (!depth) surface = d4_content;  // The image RecordResolve converts (classified above)
    if (!surface || surface->is_reflection || surface->samples != VK_SAMPLE_COUNT_1_BIT ||
        !surface->resource.image || !surface->resource.view || !surface->ever_written ||
        !surface->aspect_content.Has(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT) ||
        pending_surface_release_ids_.contains(surface->lifetime_id)) {
      refuse(item, kNdR3RefSurface);
      continue;
    }
    // r3d: the image the rename shows must be G's own image (the one D1's ps41 / the G-buffer
    // attach by d2_g's handle): the writer scan below identifies G's writers by that handle.
    if (depth && surface->descriptor.handle != d2_g.handle) {
      refuse(item, kNdR3RefSurface);
      continue;
    }
    // r3c: D2's source must be an eye image with a right-eye twin (the readers' right-eye replay
    // reads the twin of G's view; the oracle compares both eyes). Mono images are not renamed.
    if (depth && !quest_stereo::RightEye(surface->resource.image)) {
      refuse(item, kNdR3RefMono);
      continue;
    }
    if (surface->format != texture.format || surface->width != texture.width ||
        surface->height != texture.height || surface->logical_width != texture.logical_width ||
        surface->logical_height != texture.logical_height || texture.mip_levels != 1 ||
        texture.samples != VK_SAMPLE_COUNT_1_BIT || texture.view_type != VK_IMAGE_VIEW_TYPE_2D ||
        surface->aspect != texture.aspect) {
      refuse(item, kNdR3RefFormat);
      continue;
    }
    if (resolve.source_rectangle_valid &&
        (resolve.source_rectangle.left > 0 || resolve.source_rectangle.top > 0 ||
         resolve.source_rectangle.right < int32_t(surface->logical_width) ||
         resolve.source_rectangle.bottom < int32_t(surface->logical_height))) {
      refuse(item, kNdR3RefTexture);
      continue;
    }
    if (texture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || !texture.content.resolved ||
        !texture.resource.view || texture.descriptor_retirement_queued) {
      refuse(item, kNdR3RefLayout);
      continue;
    }
    NdR3ChainState::Rename& r = depth ? s.d2 : s.d4;
    r.texture = &texture;
    r.surface = surface;
    r.texture_generation = command.resolve_destination->generation;
    r.key.handle = resolve.source.handle;
    r.key.address = resolve.source.address;
    r.start = &command;
    if (depth) {
      // G's view with T's own view parameters (format, swizzle, aspect).
      NdR3ChainState::GViews& g = s.gviews;
      const VkImageAspectFlags aspect = texture.view_range.aspectMask
                                            ? texture.view_range.aspectMask
                                            : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT);
      const bool same = g.image == surface->resource.image && g.format == texture.format &&
                        std::memcmp(&g.components, &texture.view_components, sizeof(g.components)) == 0 &&
                        g.aspect == aspect && g.depth && g.stencil;
      if (!same && s.device) {
        const auto& dfn = s.device->functions();
        for (VkImageView v : {g.depth, g.stencil})
          if (v) s.retired_views.emplace_back(s.frames, v);
        g = {};
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = surface->resource.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = texture.format;
        vi.components = texture.view_components;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        VkImageView depth_view = VK_NULL_HANDLE, stencil_view = VK_NULL_HANDLE;
        bool ok = dfn.vkCreateImageView(s.device->device(), &vi, nullptr, &depth_view) == VK_SUCCESS;
        vi.components = {};
        vi.subresourceRange = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
        ok = ok && dfn.vkCreateImageView(s.device->device(), &vi, nullptr, &stencil_view) == VK_SUCCESS;
        if (ok && next_native_image_lifetime_ != std::numeric_limits<uint64_t>::max()) {
          g.image = surface->resource.image;
          g.format = texture.format;
          g.components = texture.view_components;
          g.aspect = aspect;
          g.depth = depth_view;
          g.stencil = stencil_view;
          g.lifetime = ++next_native_image_lifetime_;
        } else {
          if (depth_view) dfn.vkDestroyImageView(s.device->device(), depth_view, nullptr);
          if (stencil_view) dfn.vkDestroyImageView(s.device->device(), stencil_view, nullptr);
        }
      }
      if (!g.depth) {
        refuse(item, kNdR3RefView);
        r = {};
        continue;
      }
      r.image = surface->resource.image;
      r.view = g.depth;
      r.lifetime = g.lifetime;
    } else {
      // RT0's view as the walk will see it at R (after the swaps planned before R: the walk
      // updates prepared_surface_views_ as it goes, so NdR3ChainWalk reads it at R).
      const bool identity =
          (texture.view_components.r == VK_COMPONENT_SWIZZLE_IDENTITY || texture.view_components.r == VK_COMPONENT_SWIZZLE_R) &&
          (texture.view_components.g == VK_COMPONENT_SWIZZLE_IDENTITY || texture.view_components.g == VK_COMPONENT_SWIZZLE_G) &&
          (texture.view_components.b == VK_COMPONENT_SWIZZLE_IDENTITY || texture.view_components.b == VK_COMPONENT_SWIZZLE_B) &&
          (texture.view_components.a == VK_COMPONENT_SWIZZLE_IDENTITY || texture.view_components.a == VK_COMPONENT_SWIZZLE_A);
      if (!identity) { refuse(item, kNdR3RefView); r = {}; continue; }
      // r3c: readers of 807 in [R, E) read I0; at VRS 0 an eye scope's fragment samples its own
      // pixel inside its window, where I0 = the old 807. Foveated eye scopes (VRS >= 2x2) may read
      // a coarse fragment's texels across the window's edge: refused (replaces the VkImage guard
      // of R3, which could never hold - the G-buffer images rotate through the swaps).
      if (quest_stereo::NdDepthScopesMayFoveate()) {
        ++s.counters[item][kNdR3ChOutsideDirty];
        refuse(item, kNdR3RefFovea);
        r = {};
        continue;
      }
      r.image = surface->resource.image;  // re-read at R in the walk
      // Debt (e) allowed: P7's clear of I0 (a swap's colour clear, full rectangle) is a load-op
      // clear (gta4_native_lossless_resolve_optimization: no explicit vkCmdClearAttachments).
      // And gta4_native_clear_skips_materialization - without it RecordResolveClears runs
      // PrepareSurfaceContent on P7's surface first, which may materialize (WRITE I0) before the
      // deferred clear: the readers of 807 would see that content instead of the old 807.
      s.d4_e_ok = REXCVAR_GET(gta4_native_lossless_resolve_optimization) &&
                  REXCVAR_GET(gta4_native_clear_skips_materialization);
      if (!s.d4_e_ok) {
        // Without (e) the window ends at P7 at the latest (its clear writes I0) and the payment
        // there would copy I0 out of a texture: no saving, refused.
        refuse(item, kNdR3RefClearFlags);
        r = {};
        continue;
      }
      s.d4_r_index = i;
      // S9 one-shot: which resolve D4 renames (expected: resolve 16 = D2's resolve 20 + 1, RT0 -> 807, why=4
      // guest 2x) and the non-candidates skipped before it. First 4 plans, then on a change of the pick.
      if (s.d4_pick_logs < 4 || ((s.d4_pick_key != (uint64_t(resolve.source.handle) << 32 |
                                                    resolve.destination_texture)) &&
                                 s.d4_pick_logs < 32)) {
        ++s.d4_pick_logs;
        s.d4_pick_key = uint64_t(resolve.source.handle) << 32 | resolve.destination_texture;
        NdLog(fmt::format("nd-r3/chain: d4 pick f={} r={} src={:08X}/{:08X} dst={:08X}@{} {}x{} gs={} why={} "
                          "skipped_copy={} skipped_mono={} neg={}",
                          submitted_frame, i, resolve.source.handle, resolve.source.address,
                          resolve.destination_texture, r.texture_generation, surface->width, surface->height,
                          d4_guest_samples, d4_why, d4_skipped_copy, d4_skipped_mono,
                          REXCVAR_GET(gta4_quest_nd_chain_oracle_neg) ? 1 : 0));
      }
    }
    // The window: the first writer of the source / re-resolve after the resolve. D1's dropped
    // writes do not end it - unless D1 is predicted to keep them: on a foveating VRS setting
    // D1a is refused at record (P4 / ps41 kept, debt (b) paid inside the rename = the readers of
    // G's views see G cleared), and for a while after a frame where D1 kept a listed write.
    // at VRS >= 2x2 the refusal's cause is ps41's own foveated scope; under R4 + 0x10 (nd_r4.inc)
    // ps41 never attaches G (F1 draws into a scratch Zr) and P4 is debt (a) with the foveation
    // refusal lifted - trusted when R4 is predicted to own P4 (NdR4PredictsP4: the last recorded
    // frames did). A miss is the existing broken path (counted, 150 plans distrust). under 0x10 the
    // trust is the cvars alone (NdR4WantsP4): a window that passes D1's drops OWNS them
    // (g_nd_r3_plan.d2_through_frame / _mask below) - at record P4 is deferred and ps41 kept
    // transparent whatever D1a / R4 decide (nd_r3_plan.inc), so a miss of R4 stays exact. P4 is
    // passed only when its prepare-time shape lets it become debt (a) (g_nd_r3_plan.p4_ownable): else
    // the window ends at P4 (the copy there, as before).
    // Without 0x10 nothing changes (d1_trusted = !NdDepthScopesMayFoveate(), no ownership).
    const bool r4_p4 = NdR4WantsP4();
    const bool d1_trusted = (!quest_stereo::NdDepthScopesMayFoveate() || r4_p4) && !s.d2_distrust;
    uint32_t passed_drops = 0;  // bits of g_writes_dropped the D2 scan passed
    const auto dropped = [&](size_t index) {
      if (!depth || !d1_trusted) return false;
      const int k = NdR3PlanGWriteDroppedIndex(submitted_frame, Id(commands, index));
      if (k < 0) return false;
      if (r4_p4 && k == 0 && !g_nd_r3_plan.p4_ownable) return false;  // (P4 not ownable)
      passed_drops |= 1u << k;
      return true;
    };
    if (depth) {
      // r3d: G's writers by G's OWN descriptor (d2_g = ps41's depth-stencil, the image checked
      // above), not resolve 20's source descriptor r.key (RT0's surface): with r.key and the
      // address rule every window ended at P8, the handoff into d810 (kind 4, flow 1095) - d810's
      // address word equals G's / RT0's (0x00010000) - so the copy ran every frame before P8.
      const NdR3RenameScan scan = NdR3ScanRename(access, i, r.texture_generation, d2_g, depth, dropped);
      if (lite) {  // (B: the self-check re-runs this scan over Of())
        NdR3ChainState::LiteChk& lc = s.lite_chk;
        lc.d2 = true;
        lc.d2_start = i;
        lc.d2_generation = r.texture_generation;
        lc.d2_source = d2_g;
        lc.d1_trusted = d1_trusted;
        lc.r4_p4 = r4_p4;
        lc.p4_ownable = g_nd_r3_plan.p4_ownable;
        lc.d2_scan = scan;
      }
      r.end = scan.end != SIZE_MAX ? Id(commands, scan.end) : nullptr;
      if (scan.through_dropped && r4_p4) {
        g_nd_r3_plan.d2_through_frame = submitted_frame;
        g_nd_r3_plan.d2_through_mask = passed_drops;
      }
      s.counters[item][kNdR3ChReaders] += scan.readers;
      // One-shot diagnostic (first planned frames, then on a change of the window's shape).
      // B1 D2-3 (gta4_quest_nd_hooks 8): keyed by the shape (end - x, kind, readers) instead of the
      // absolute x (which alternates between two frame shapes: a line nearly every frame), and after the
      // first 4 lines at most one per kNdR3WindowLogEvery plans (the skipped changes counted).
      NdR3ChainState::WindowLog& w = s.d2_log;
      const bool shape_key = (nd_hooks_ & kNdHookLog) != 0;
      const size_t rel_end = scan.end != SIZE_MAX ? scan.end - i : SIZE_MAX;
      const bool changed = shape_key ? (w.end != rel_end || w.kind != scan.end_kind || w.readers != scan.readers)
                                     : (w.start != i || w.end != scan.end || w.kind != scan.end_kind);
      ++w.since;
      if (w.count < 4 || changed) {
        if (shape_key && w.count >= 4 && w.since < kNdR3WindowLogEvery) {
          ++w.suppressed;
        } else {
          ++w.count;
          w.start = shape_key ? 0 : i;
          w.end = shape_key ? rel_end : scan.end;
          w.kind = scan.end_kind;
          w.readers = scan.readers;
          NdLog(fmt::format("nd-r3/chain: d2 plan f={} x={} end={} kind={} readers={} after={} "
                            "src={:08X}/{:08X} g={:08X}/{:08X} {}x{} d1_trusted={}{}",
                            submitted_frame, i,
                            scan.end != SIZE_MAX ? std::to_string(scan.end) : std::string("-"),
                            scan.end_kind, scan.readers, scan.readers_after, resolve.source.handle,
                            resolve.source.address, d2_g.handle, d2_g.address, surface->width,
                            surface->height, d1_trusted ? 1 : 0,
                            shape_key ? fmt::format(" suppressed={}", w.suppressed) : std::string()));
          w.since = 0;
          w.suppressed = 0;
        }
      }
    } else {
      // D4: the window is found by the walk (I0 followed through the planned swaps); the scan
      // only counts the readers of 807 by guest keys (informational).
      r.end = nullptr;
      const NdR3RenameScan scan = NdR3ScanRename(access, i, r.texture_generation, r.key, depth, dropped);
      s.counters[item][kNdR3ChReaders] += scan.readers + scan.readers_after;
      if (s.d4_e_ok) ++s.d4x[kNdR3D4xEPlanned];
    }
    r.planned = true;
    r.sample = !r.observe && oracle_due(item);
    // S9 negative control: on this D4 oracle frame the walk does not defer P7 (no debt (e)): the window
    // ends at P7 and the compare runs right AFTER it (NdR3ChainAfterResolve) - P7's clear wrote I0, so the
    // oracle must report differences (CONTROL_OK). Readers after P7 read 807 (converted at R on an oracle
    // frame): the picture is the oracle frame's.
    if (!depth) s.d4_neg = r.sample && REXCVAR_GET(gta4_quest_nd_chain_oracle_neg) != 0;
    nd_r3_chain_walk_ = true;
  }
  // --- D3: the scene-coverage handoff.
  s.d3_window.clear();
  s.d3_window_flags.clear();
  if (chain & kNdR3ChainD3) {
    // r3d: G = the image the handoff samples under D2's rename = G's OWN descriptor (d2_g, the
    // depth-stencil D1's ps41 attaches), not resolve 20's source descriptor s.d2.key (RT0's
    // surface 402266C0, address word 0x00010000 like d810): the planner identifies attachments
    // by handle.
    NdR3PlanKey g_key = s.d2.planned ? d2_g : NdR3PlanKey{};
    // r3d: the window [first, last) as " index:type[:ps<hash>][:d<handle>/<address><u|-><w>]"
    // (u = depth-stencil used, w = may write it), recorded in s.d3_window for the record flags.
    const auto describe = [&](size_t first, size_t last) {
      std::string desc;
      s.d3_window.clear();
      for (size_t k = first; k < last && k < commands.size(); ++k) {
        const NativeCommand& c = *View(commands, k);
        const NdR3PlanCmd pc = access.at(k);
        s.d3_window.push_back(&c);
        const NativeShader* ps = c.pipeline_state ? c.pipeline_state->pixel_shader_resource : nullptr;
        desc += fmt::format(
            " {}:{}{}{}", k, CommandTypeName(c.type),
            ps ? fmt::format(":ps{:016X}", ps->hash) : std::string(),
            (pc.kind == NdR3PlanKind::kDraw || pc.kind == NdR3PlanKind::kClear) && pc.depth.handle
                ? fmt::format(":d{:08X}/{:08X}{}{}", pc.depth.handle, pc.depth.address,
                              pc.depth_used ? "u" : "-", pc.ds_write ? "w" : "")
                : std::string());
      }
      s.d3_window_flags.assign(s.d3_window.size(), 0);
      return desc;
    };
    // (B: over the records' handoff list - the frame's handoffs in order.)
    const std::vector<uint32_t>* const lite_handoffs = lite ? &lite->f->handoffs : nullptr;
    const size_t handoff_scan = lite_handoffs ? lite_handoffs->size() : commands.size();
    for (size_t hi = 0; hi < handoff_scan; ++hi) {
      const size_t i = lite_handoffs ? size_t((*lite_handoffs)[hi]) : hi;
      const NativeCommand& command = *Cmd(commands, i);
      if (command.type != CommandType::kDepthSurfaceHandoff) continue;
      const NdR3PlanCmd h = access.at(i);
      if (!h.rebuild) continue;
      ++s.counters[1][kNdR3ChPlanned];
      if (diagnostic) { refuse(1, kNdR3RefDiagnostic); break; }
      // r3e: the right eye. P8 begins and ends inside RecordDepthSurfaceHandoff, so its right-eye replay
      // (ReplayScope: FoveationFor on the stored VkRenderingInfo) still sees the attachment structs and
      // runs with the rate map, as its left scope. P11 is begun by the draw path and ends commands
      // later: the stored info's attachment pointers are stale then (the R0 defect) and P11's right eye
      // (evidently) runs 1x1 - unless the replay copies the left scope's map
      // (gta4_quest_right_fsr_from_left). The handoff writes FragDepth per coarse fragment (Adreno 740
      // keeps the rate with shader depth writes - the R difference itself shows it), so a fold changes
      // the right eye's d810 outside the fovea (d3_o_vrs4: R 132/132 samples, L 0/132; 683392 px on
      // windowed frames, 1074240 on the 8 whole-eye ones = 3/4 of the 8 px-texel 2x2 ring, 683698 /
      // 1074240 predicted: one R path ran 2x2 over the whole ring, the other 1x1 - ). Refused while eye
      // depth scopes may be foveated and the right eye does not take the left scope's map: today's P8 in
      // place (exact).
      if (quest_stereo::NdDepthScopesMayFoveate() && !quest_stereo::NdRightFsrFromLeft()) {
        ++s.counters[1][kNdR3ChOutsideDirty];  // logged as "fovea"
        refuse(1, kNdR3RefFovea);
        break;
      }
      const NdR3HandoffPlan plan = NdR3PlanHandoff(access, i, g_key);
      if (lite) {  // (B: the self-check re-runs it over Of())
        s.lite_chk.d3 = true;
        s.lite_chk.d3_h = i;
        s.lite_chk.d3_g = g_key;
        s.lite_chk.d3_plan = plan;
      }
      if (plan.reason) {
        refuse(1, kNdR3RefHandoffPlan);
        // (r3d: with the window - the r3d planner identifies attachments by handle; "none" here
        // would mean no later draw attaches the handoff destination's handle.)
        if (s.refused[1][kNdR3RefHandoffPlan] <= 4)
          NdLog(fmt::format("nd-r3/chain: d3 refused f={} reason={} h={} dst={:08X}/{:08X} window:{}",
                            submitted_frame, kNdR3HandoffReasons[plan.reason < 9 ? plan.reason : 0],
                            i, h.handoff_destination.handle, h.handoff_destination.address,
                            describe(i, i + kNdR3D3LogWindow)));
        break;
      }
      // The deferred draw samples what the descriptor written at H names (G's view inside D2's
      // rename): D2's copy-on-write point E in (H, P11) is followed by a write of G (or a D1
      // payment clearing it) before the draw - refuse.
      bool d2_end_between = false;
      if (s.d2.planned && s.d2.end)
        for (size_t k = i + 1; k < plan.p11 && !d2_end_between; ++k)
          d2_end_between = Id(commands, k) == s.d2.end;
      if (d2_end_between) {
        refuse(1, kNdR3RefHandoffPlan);
        break;
      }
      // r3d: the fold may happen in any first d810 scope before the horizon; D2's copy-on-write
      // point in [P11, horizon) caps it (the writer of G follows it; the late P8 at that command
      // runs after D2's payment, which only copies G).
      size_t horizon = plan.horizon;
      if (s.d2.planned && s.d2.end)
        for (size_t k = plan.p11; k < commands.size() && k < horizon; ++k)
          if (Id(commands, k) == s.d2.end) {
            horizon = k;
            break;
          }
      s.d3.planned = true;
      s.d3.h = &command;
      s.d3.p11 = Id(commands, plan.p11);
      s.d3.check = horizon != SIZE_MAX ? Id(commands, horizon) : nullptr;  // r3d: the horizon
      s.d3.run_end = plan.check != SIZE_MAX ? Id(commands, plan.check) : nullptr;
      s.d3.h_index = i;
      s.d3.p11_index = plan.p11;
      s.d3.run_end_index = plan.check;
      s.d3.horizon_index = horizon;
      s.d3.ds_writer_index = plan.ds_writer;
      s.d3.stop_keys.d810 = h.handoff_destination;  // r3d (NdR3ChainDue)
      s.d3.stop_keys.g = g_key;
      s.d3.stop_keys.source = h.handoff_source;
      s.d3.sample = oracle_due(1);
      if (horizon == SIZE_MAX) ++s.d3x[kNdR3D3xHorizonEnd];
      // r3d one-shot diagnostics: the first frames and every change of the plan's shape. The
      // window H .. horizon (capped) with each command's kind, pixel shader, depth binding and use.
      if (s.d3_logs < 6 || s.d3_log_p11 != plan.p11 - i || s.d3_log_run_end != plan.check - i ||
          s.d3_log_horizon != (horizon == SIZE_MAX ? SIZE_MAX : horizon - i)) {
        s.d3_log_p11 = plan.p11 - i;
        s.d3_log_run_end = plan.check - i;
        s.d3_log_horizon = horizon == SIZE_MAX ? SIZE_MAX : horizon - i;
        if (s.d3_logs < 64) {
          s.d3.log = true;
          const size_t last =
              std::min(horizon == SIZE_MAX ? commands.size() : horizon + 1, i + kNdR3D3LogWindow);
          const std::string desc = describe(i, last);
          NdLog(fmt::format("nd-r3/chain: d3 plan f={} h={} p11={} run_end={} horizon={} "
                            "ds_writer={} dst={:08X}/{:08X} g={:08X}/{:08X} window:{}",
                            submitted_frame, i, plan.p11,
                            plan.check != SIZE_MAX ? std::to_string(plan.check) : std::string("-"),
                            horizon != SIZE_MAX ? std::to_string(horizon) : std::string("-"),
                            plan.ds_writer != SIZE_MAX ? std::to_string(plan.ds_writer) : std::string("-"),
                            h.handoff_destination.handle, h.handoff_destination.address,
                            g_key.handle, g_key.address, desc));
        }
      }
      break;
    }
  }
}

// Top of a prepare walk step: begin / end the renames (prepared_texture_views_ entries).
bool Gta4NativeGraphicsSystem::NdR3ChainWalk(const NativeCommand& command) {
  if (!nd_r3_chain_) return false;
  NdR3ChainState& s = *nd_r3_chain_;
  bool changed = false;
  const size_t index = s.walk_index++;
  // D4 (r3c): follow I0 through the planned resolve swaps (nd_r3_chain_plan.h NdR3ImageTrack).
  // A resolve is finalized one step later (PlanResolveSwap decides during its own step); the
  // window may then end AT that resolve (it samples nothing: the unrename here is in time).
  if (s.d4.active) {
    const NdR3ChainAccess acc{nullptr, this};
    NdR3ImageTrack& t = s.d4_track;
    if (s.d4_prev) {
      const NativeCommand& prev = *s.d4_prev;
      const PlannedResolveSwap* swap = nullptr;
      for (size_t k = s.d4.swaps_seen; k < planned_resolve_swaps_.size(); ++k)
        if (planned_resolve_swaps_[k].command == &prev) swap = &planned_resolve_swaps_[k];
      const NdR3PlanCmd pc = acc.Of(prev);
      const uint64_t swap_generation =
          swap && swap->command && swap->command->resolve_destination
              ? swap->command->resolve_destination->generation
              : 0;
      const bool had_e = t.e != SIZE_MAX;
      NdR3TrackResolve(t, s.d4_prev_index, pc, swap ? swap->surface : nullptr, pc.source,
                       swap ? swap->texture : nullptr, swap_generation,
                       s.d4_e_ok && !s.d4_neg);  // (S9: the negative control ends at P7)
      if (!had_e && t.e != SIZE_MAX) s.d4_e_cmd = &prev;
      if (t.Ended()) s.d4.end = &prev;
    }
    s.d4.swaps_seen = planned_resolve_swaps_.size();
    s.d4_prev = nullptr;
    if (!t.Ended()) {
      if (command.type == CommandType::kResolve && &command == s.walk_last) {
        // no later step finalizes the frame's last resolve - conservative rule.
        NdR3TrackTailResolve(t, index, acc.Of(command));
        if (t.Ended()) s.d4.end = &command;
      } else if (command.type == CommandType::kResolve) {
        s.d4_prev = &command;
        s.d4_prev_index = index;
      } else if (command.type == CommandType::kDrawPrimitive ||
                 command.type == CommandType::kDrawPrimitiveUp ||
                 command.type == CommandType::kDrawIndexedPrimitive ||
                 command.type == CommandType::kClear) {
        NdR3TrackCommand(t, index, acc.Of(command));
        if (t.Ended()) s.d4.end = &command;
      }
    }
    if (t.Ended()) {
      s.d4.active = false;
      s.d4.ended = true;
      changed |= NdR3ChainUnrename(s.d4.texture, s.d4.view, false);
    }
  }
  for (NdR3ChainState::Rename* r : {&s.d2, &s.d4}) {
    if (!r->planned) continue;
    if (r == &s.d2 && r->active && r->end == &command) {
      r->active = false;
      r->ended = true;
      changed |= NdR3ChainUnrename(r->texture, r->view, false);
    }
    if (!r->active && !r->ended && r->start == &command) {
      // A planned resolve swap already rebinds this texture (its entry would be overwritten and
      // then erased at the window's end): no rename.
      if (prepared_texture_views_.contains(r->texture)) {
        r->planned = false;
        const uint32_t item = r == &s.d2 ? 0u : 2u;
        ++s.counters[item][kNdR3ChRefused];
        ++s.refused[item][kNdR3RefView];
        continue;
      }
      if (r == &s.d4) {
        // RT0's view at R (as PlanResolveSwap's paged path reads it).
        const auto entry = prepared_surface_views_.find(r->surface);
        if (entry != prepared_surface_views_.end()) {
          r->view = entry->second.view;
          r->lifetime = entry->second.lifetime;
          // The swap moved another image in: refuse (its VkImage is not known here).
          r->planned = false;
          ++s.counters[2][kNdR3ChRefused];
          ++s.refused[2][kNdR3RefView];
          continue;
        }
        if (!r->surface->swap_descriptor_lifetime) {
          if (next_native_image_lifetime_ == std::numeric_limits<uint64_t>::max()) {
            r->planned = false;
            continue;
          }
          r->surface->swap_descriptor_lifetime = ++next_native_image_lifetime_;
        }
        r->view = r->surface->resource.view;
        r->lifetime = r->surface->swap_descriptor_lifetime;
        r->image = r->surface->resource.image;
        r->swaps_seen = planned_resolve_swaps_.size();
        // I0 is held by RT0's surface (guest memory = R's source); R itself is not tracked.
        s.d4_track = NdR3TrackBegin(r->surface, r->key, r->texture_generation);
        s.d4_prev = nullptr;
        s.d4_e_cmd = nullptr;
      }
      prepared_texture_views_[r->texture] = {r->view, r->lifetime};
      changed = true;
      r->active = true;
    }
  }
  nd_r3_chain_walk_ = (s.d2.planned && !s.d2.ended) || (s.d4.planned && !s.d4.ended);
  return changed;
}

// Removes a rename's prepared view (only its own entry: a planned swap may own the key).
bool Gta4NativeGraphicsSystem::NdR3ChainUnrename(const NativeTextureImage* texture, VkImageView view,
                                                bool observe) {
  if (observe || !texture) return false;
  const auto entry = prepared_texture_views_.find(texture);
  if (entry == prepared_texture_views_.end() || entry->second.view != view) return false;
  prepared_texture_views_.erase(entry);
  return true;
}

// --------------------------------------------------------------------------- debts ----
bool Gta4NativeGraphicsSystem::NdR3ChainPayThunk(void* context, void* command_buffer,
                                                uint32_t debt, uint32_t reason) {
  return context && static_cast<Gta4NativeGraphicsSystem*>(context)->NdR3ChainPay(
                        static_cast<VkCommandBuffer>(command_buffer), debt, reason);
}

bool Gta4NativeGraphicsSystem::NdR3ChainPay(VkCommandBuffer command_buffer, uint32_t debt,
                                           uint32_t reason) {
  if (!nd_r3_chain_ || !command_buffer) return false;
  NdR3ChainState& s = *nd_r3_chain_;
  if (!s.device) return false;
  const auto& dfn = s.device->functions();
  const auto surface_alive = [&](const NativeSurfaceImage* surface, uint64_t lifetime, VkImage image) {
    if (!surface) return false;
    for (const auto& candidate : native_surface_images_)
      if (candidate.get() == surface)
        return surface->lifetime_id == lifetime && surface->resource.image == image;
    return false;
  };
  const auto texture_alive = [&](NativeTextureImage* t, uint64_t generation, VkImage image) {
    const auto entry = native_texture_images_.find(generation);
    return entry != native_texture_images_.end() && entry->second.get() == t && t &&
           t->resource.image == image;
  };
  if (debt == kNdR3DebtB) {
    NdR3ChainState::DebtB& b = s.debt_b;
    // Paid by someone else while the rename is live, whatever the reason (D1 kept a write of G
    // it had listed as dropped, or pays its debt (a) - a clear of G - before a resolve reading
    // G): G is about to be written while the draws prepared after this point still sample it -
    // a broken plan (counted). D2's own payments leave the window first (NdR3ChainBeforeCommand)
    // or run before it opens (NdR3D2AtResolve). The next plans do not rely on D1's list.
    if ((nd_r3_chain_frame_ & 1u) && s.d2.in_window) {
      s.d2.in_window = false;
      s.d2_distrust = 150;
      ++s.counters[0][kNdR3ChBroken];
      NdLog(fmt::format("nd-r3/chain: d2 broken f={} reason={} (debt b paid inside the rename: "
                        "G written there, a dropped write was kept)", s.plan_frame,
                        kNdR3PayReasonNames[reason < kNdR3PayReasonCount ? reason : 0]));
    }
    if (!surface_alive(b.g, b.g_lifetime, b.g_image) ||
        !texture_alive(b.t, b.t_generation, b.t_image)) {
      NdLog(fmt::format("nd-r3/chain: debt b LOST reason={} (G or 805 gone)",
                        kNdR3PayReasonNames[reason < kNdR3PayReasonCount ? reason : 0]));
      return false;
    }
    NativeSurfaceImage& g = *b.g;
    NativeTextureImage& t = *b.t;
    // The old kCopy of RecordResolve: full extent, depth (+ stencil when it copies it).
    const NativeImageLayoutSynchronization gs = ImageLayoutSynchronization(g.layout, g.aspect);
    const NativeImageLayoutSynchronization ts = ImageLayoutSynchronization(t.layout, t.aspect);
    std::array<VkImageMemoryBarrier, 2> barriers{};
    for (auto& barrier : barriers) {
      barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    }
    barriers[0].srcAccessMask = gs.access;
    barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].oldLayout = g.layout;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].image = g.resource.image;
    barriers[0].subresourceRange = {g.aspect, 0, 1, 0, 1};
    barriers[1].srcAccessMask = ts.access;
    barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].oldLayout = t.layout;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].image = t.resource.image;
    barriers[1].subresourceRange = {t.aspect, 0, 1, 0, 1};
    dfn.vkCmdPipelineBarrier(command_buffer, gs.stages | ts.stages, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 2, barriers.data());
    std::array<VkImageCopy, 2> copies{};
    uint32_t count = 0;
    for (const VkImageAspectFlags aspect : {VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                            VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)}) {
      if (!(t.aspect & aspect)) continue;
      if (aspect == VK_IMAGE_ASPECT_STENCIL_BIT && !b.stencil) continue;
      VkImageCopy& copy = copies[count++];
      copy.srcSubresource = {aspect, 0, 0, 1};
      copy.dstSubresource = {aspect, 0, 0, 1};
      copy.extent = {g.width, g.height, 1};
    }
    dfn.vkCmdCopyImage(command_buffer, g.resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       t.resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, copies.data());
    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barriers[1]);
    g.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return true;
  }
  const char* const why_paid = kNdR3PayReasonNames[reason < kNdR3PayReasonCount ? reason : 0];
  if (debt == kNdR3DebtD) {
    NdR3ChainState::DebtD& d = s.debt_d;
    (void)surface_alive;
    if (d.source_cleared) {
      // (e) was discharged (I0 cleared to V) while (d) stayed open: the conversion cannot be
      // replayed any more. Expected never (the frame start pays (d) when a reader of 807 precedes
      // its own resolve 16); counted.
      ++s.d4x[kNdR3D4xDSourceCleared];
      NdLog(fmt::format("nd-r3/chain: debt d LOST reason={} (I0 already cleared by (e))", why_paid));
      return false;
    }
    NativeSurfaceImage* holder = nullptr;
    NativeTextureImage* holder_texture = nullptr;
    if (!texture_alive(d.t, d.t_generation, d.t_image) ||
        !NdR3D4Holder(d.s_image, &holder, &holder_texture)) {
      NdLog(fmt::format("nd-r3/chain: debt d LOST reason={} (I0 or 807 gone)", why_paid));
      return false;
    }
    if (!holder) {
      // r3c: I0 sits in a texture (a window end between P3 and P7): copy it whole into 807
      // (same RGBA8 format and size: the conversion is a byte identity inside the window; outside
      // it no reader samples 807 at VRS 0 - D4 is refused when eye scopes may be foveated).
      NativeTextureImage& src = *holder_texture;
      NativeTextureImage& dst = *d.t;
      if (src.width != dst.width || src.height != dst.height || src.format != dst.format) {
        NdLog(fmt::format("nd-r3/chain: debt d LOST reason={} (I0 in a texture of another shape)", why_paid));
        return false;
      }
      ++s.d4x[kNdR3D4xCowCopy];
      const NativeImageLayoutSynchronization ss = ImageLayoutSynchronization(src.layout, src.aspect);
      const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(dst.layout, dst.aspect);
      NdLaBarrier(dfn, command_buffer, src.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, src.layout,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ss.stages, ss.access,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      NdLaBarrier(dfn, command_buffer, dst.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, dst.layout,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ds.stages, ds.access,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      VkImageCopy copy{};
      copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.extent = {dst.width, dst.height, 1};
      dfn.vkCmdCopyImage(command_buffer, src.resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         dst.resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
      const VkPipelineStageFlags shader_stages =
          VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      NdLaBarrier(dfn, command_buffer, src.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, shader_stages,
                  VK_ACCESS_SHADER_READ_BIT);
      NdLaBarrier(dfn, command_buffer, dst.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, shader_stages,
                  VK_ACCESS_SHADER_READ_BIT);
      src.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      dst.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      if (s.d4x[kNdR3D4xCowCopy] <= 4)
        NdLog(fmt::format("nd-r3/chain: d4 cow_copy f={} reason={} (I0 in a texture: whole copy)",
                          s.plan_frame, why_paid));
      return true;
    }
    // The conversion's scope must get the treatment it had at R (another frame: re-checked).
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = d.t->resource.view;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea.extent = {d.t->width, d.t->height};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &attachment;
    if (!quest_stereo::SameScopeTreatment(d.treatment,
                                          quest_stereo::GetScopeTreatment(command_buffer, info))) {
      NdLog(fmt::format("nd-r3/chain: debt d LOST reason={} (treatment changed)", why_paid));
      return false;
    }
    const NdR3RcArgs& a = s.rc;
    // (r3c: from the surface holding I0 now - RT0's at R, or the one a planned swap moved it to.)
    const bool ok = RecordResolveConversion(
        command_buffer, *holder, *d.t, a.level, a.source_left, a.source_top, a.source_width,
        a.source_height, a.destination_x, a.destination_y, a.destination_width,
        a.destination_height, a.source_view, a.requested_view, a.sample_select, a.exponent);
    if (!ok) NdLog("nd-r3/chain: debt d LOST (conversion recording failed)");
    return ok;
  }
  if (debt == kNdR3DebtE) {
    // r3c: P7's colour clear of I0, replayed: the clear scope RecordResolveClears would have
    // begun (I0's view, full extent, load-op CLEAR V, STORE) with P7's treatment (re-checked).
    NdR3ChainState::DebtE& e = s.debt_e;
    NativeSurfaceImage* holder = nullptr;
    NativeTextureImage* holder_texture = nullptr;
    if (!NdR3D4Holder(e.image, &holder, &holder_texture) || !holder || !holder->resource.view) {
      NdLog(fmt::format("nd-r3/chain: debt e LOST reason={} (I0 gone or not in a surface)", why_paid));
      return false;
    }
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = holder->resource.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.clearValue.color = e.value;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea.extent = {holder->width, holder->height};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &attachment;
    if (holder->width != e.width || holder->height != e.height ||
        !quest_stereo::SameScopeTreatment(e.treatment,
                                          quest_stereo::GetScopeTreatment(command_buffer, info))) {
      NdLog(fmt::format("nd-r3/chain: debt e LOST reason={} (treatment changed)", why_paid));
      return false;
    }
    if (holder->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
      const NativeImageLayoutSynchronization hs = ImageLayoutSynchronization(holder->layout, holder->aspect);
      NdLaBarrier(dfn, command_buffer, holder->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  holder->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, hs.stages, hs.access,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      holder->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    dfn.vkCmdBeginRendering(command_buffer, &info);
#if REX_PLATFORM_ANDROID
    if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, "d4e-pay");
#endif
    dfn.vkCmdEndRendering(command_buffer);
    ++s.d4x[kNdR3D4xEPaid];
    return true;
  }
  return false;
}

// r3c: the object holding VkImage `image` now (a surface, else a texture). False: none.
bool Gta4NativeGraphicsSystem::NdR3D4Holder(VkImage image, NativeSurfaceImage** surface,
                                            NativeTextureImage** texture) {
  if (surface) *surface = nullptr;
  if (texture) *texture = nullptr;
  if (!image) return false;
  // Fast path: the objects this frame's swaps exchange images between (where I0 travels).
  for (const PlannedResolveSwap& swap : planned_resolve_swaps_) {
    if (swap.surface && swap.surface->resource.image == image) {
      if (surface) *surface = swap.surface;
      return true;
    }
    if (swap.texture && swap.texture->resource.image == image) {
      if (texture) *texture = swap.texture;
      return true;
    }
  }
  for (const auto& candidate : native_surface_images_)
    if (candidate && candidate->resource.image == image) {
      if (surface) *surface = candidate.get();
      return true;
    }
  for (const auto& entry : native_texture_images_)
    if (entry.second && entry.second->resource.image == image) {
      if (texture) *texture = entry.second.get();
      return true;
    }
  return false;
}

// RecordNativeFrame, after NdR3Latch: hooks live for this frame, open debts paid when due.
void Gta4NativeGraphicsSystem::NdR3ChainFrameStart(VkCommandBuffer command_buffer,
                                                  uint32_t submitted_frame) {
  nd_r3_chain_frame_ = 0;
  nd_r3_chain_recording_ = true;  // inside quest_stereo::BeginFrame .. EndFrame from here
  if (!nd_r3_chain_) {
    // r3c: only the chain items' own debts (none can be open without the state). The first
    // version paid D1's debt (a) here at EVERY frame start while D2..D4 had never been on (the
    // d1 step: P4 recorded as a frame-start payment, paid_start 1.00, dsdir.x unchanged); (a)
    // is settled by D1 (nd_r3_plan.inc: discharge at P-2, observers, NdR3PlanFrame's start
    // rule).
    const uint32_t chain_debts = (1u << kNdR3DebtB) | (1u << kNdR3DebtD) | (1u << kNdR3DebtE);
    if (g_nd_r3_debts.open & chain_debts) NdR3PayDebts(command_buffer, chain_debts, kNdR3PayFrameStart);
    return;
  }
  NdR3ChainState& s = *nd_r3_chain_;
  s.slot = active_frame_slot_ & 1u;
  ++s.latch;
  const bool planned = s.plan_frame == submitted_frame;
  // Debts this frame does not supersede are paid before its first command.
  uint32_t pay = 0;
  if (NdR3DebtOpen(kNdR3DebtB) && (!planned || s.pay_b_at_start)) pay |= 1u << kNdR3DebtB;
  if (NdR3DebtOpen(kNdR3DebtD) && (!planned || s.pay_d_at_start)) pay |= 1u << kNdR3DebtD;
  // r3c debt (e): paid now unless this frame's plan expects its discharge scope (e_first); (d)
  // goes with it (its conversion reads I0 before the clear).
  // Also on an R3 old-path frame (oracle / diagnostic / probe, g_nd_r3.old_path, set by
  // NdR3PlanFrame before this): its P-2 must LOAD as today (the O-G / O-R3 references), as D1 pays
  // (a) there.
  if (NdR3DebtOpen(kNdR3DebtE) &&
      (!planned || g_nd_r3.old_path || s.pay_e_at_start || !s.e_first)) {
    pay |= 1u << kNdR3DebtE;
    if (NdR3DebtOpen(kNdR3DebtD)) pay |= 1u << kNdR3DebtD;
  }
  // Debt (d) may be superseded by this frame's resolve 16 only when that conversion covers what
  // the skipped one would have written: the same eye windows, or whole eyes. Otherwise (a window
  // change the frame-end prediction did not see) it is paid now - the payer re-checks the
  // treatment and counts it LOST when it differs (the old 807 kept the other window's texels).
  if (NdR3DebtOpen(kNdR3DebtD) && !(pay & (1u << kNdR3DebtD))) {
    const auto entry = native_texture_images_.find(s.debt_d.t_generation);
    NativeTextureImage* t = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
    if (t && t == s.debt_d.t && t->resource.view) {
      VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      attachment.imageView = t->resource.view;
      VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
      info.renderArea.extent = {t->width, t->height};
      info.layerCount = 1;
      info.colorAttachmentCount = 1;
      info.pColorAttachments = &attachment;
      const quest_stereo::ScopeTreatment now = quest_stereo::GetScopeTreatment(command_buffer, info);
      const bool whole = now.kind != 1 ||
                         (now.left_area.extent.width >= t->width &&
                          now.left_area.extent.height >= t->height &&
                          now.right_area.extent.width >= t->width &&
                          now.right_area.extent.height >= t->height);
      if (!whole && !quest_stereo::SameScopeTreatment(now, s.debt_d.treatment))
        pay |= 1u << kNdR3DebtD;
    } else {
      pay |= 1u << kNdR3DebtD;  // (the payer counts it LOST)
    }
  }
  if (pay) NdR3PayDebts(command_buffer, pay, kNdR3PayFrameStart);
  if (!planned) return;
  // Bit 8 (r3c): debt (e) waits for its discharge scope; e_next pays it if that did not happen.
  const bool e_watch = NdR3DebtOpen(kNdR3DebtE) && s.e_first;
  nd_r3_chain_frame_ = uint8_t((s.d2.planned ? 1u : 0u) | (s.d3.planned ? 2u : 0u) |
                               (s.d4.planned ? 4u : 0u) | (e_watch ? 8u : 0u));
  // An R3 old-path frame crossed by D2's window (the M4
  // miss: P4 / ps41 on today's path while the readers sample G) is owned too - D2's micro-oracle
  // checks it whenever the oracle is on (G vs 805 at E, both eyes).
  if (g_nd_r3.old_path && s.d2.planned && s.oracle && g_nd_r3_plan.d2_through_frame == submitted_frame &&
      g_nd_r3_plan.d2_through_mask && g_nd_r3_plan.d2_failsafe_off_frame != submitted_frame)
    s.d2.sample = true;
  if (s.chain || s.report_frames) ++s.report_frames;
}

bool Gta4NativeGraphicsSystem::NdR3ChainDue(const NativeCommand* command) const {
  // the record loop's current command (called for every command while any frame bit is set - bit
  // 8 from the frame start while debt (e) awaits its discharge), for NdR3DebtEScope.
  nd_r3_chain_->e_cur = command;
  const NdR3ChainState& s = *nd_r3_chain_;
  // r3d D3 diagnostics: the record loop reached the planned P11 / the end of its planned run
  // while the handoff was pending; on log frames, which window commands it reached (flag 1).
  // (Commands dropped before this point - culling / skips at the loop top, merged members - and
  // commands dropped later before their scope begin are told apart by flags 1 / 2.)
  if (s.d3.planned) {
    NdR3ChainState& m = *nd_r3_chain_;
    if (s.d3.pending && command == s.d3.p11) m.d3.p11_seen = true;
    if (s.d3.pending && command == s.d3.run_end) m.d3.run_end_pending = true;
    if (s.d3.log)
      for (size_t k = 0; k < s.d3_window.size(); ++k)
        if (s.d3_window[k] == command) {
          m.d3_window_flags[k] |= 1u;
          break;
        }
  }
  // r3d: the D3 oracle compares d810 before the first later draw of d810's image that may write
  // depth-stencil (the reference is today's P8 only).
  const bool d3_compare_before =
      s.d3.compare_due && s.d3.folded && command && command->pipeline_state &&
      s.d3.dst_handle && command->pipeline_state->depth_stencil.handle == s.d3.dst_handle &&
      (command->type == CommandType::kDrawPrimitive || command->type == CommandType::kDrawPrimitiveUp ||
       command->type == CommandType::kDrawIndexedPrimitive || command->type == CommandType::kClear) &&
      (command->type == CommandType::kClear || NdR3D3WritesDs(command->fixed_function_state));
  // the horizon rule on the command itself (Handoff::stop_keys) and D2's copy-on-write point, not
  // only the planned horizon pointer: a planned horizon the record loop skips before this hook
  // (small-draw culling, a lazily skipped resolve, the shadow window) would otherwise let the
  // pending handoff (or the oracle compare) run past the next write of d810 / G / the source. On a
  // planned frame no such command lies in (H, P11) (the planner refuses there), so this only
  // flushes at the horizon or later. Evaluated only while pending / a fold's compare is due.
  bool d3_stop = false;
  if (command && (s.d3.pending || (s.d3.compare_due && s.d3.folded))) {
    d3_stop = (s.d2.end && command == s.d2.end) ||
              NdR3HandoffStop(NdR3ChainAccess{nullptr, this}.Of(*command), s.d3.stop_keys);
    nd_r3_chain_->d3.stop_at = d3_stop ? command : nullptr;
  }
  // (S2: the return expression is nd_due_pure.h NdR3ChainDueTerms, factored unchanged; the head-time proof's
  // NdR3ChainDuePure below computes the same two D3 terms without any write.)
  return NdR3ChainDueTerms(s, command, nd_r3_chain_frame_, d3_compare_before, d3_stop);
}

// NdR3ChainDue's verdict without its writes (e_cur, the D3 p11_seen / run_end_pending / window flags, d3.stop_at):
// the same D3 terms from the command, then the same return expression. A G native's proof at its run head asks about
// a native's view (never a planned pointer).
bool Gta4NativeGraphicsSystem::NdR3ChainDuePure(const NativeCommand* command) const {
  const NdR3ChainState& s = *nd_r3_chain_;
  const bool d3_compare_before =
      s.d3.compare_due && s.d3.folded && command && command->pipeline_state &&
      s.d3.dst_handle && command->pipeline_state->depth_stencil.handle == s.d3.dst_handle &&
      (command->type == CommandType::kDrawPrimitive || command->type == CommandType::kDrawPrimitiveUp ||
       command->type == CommandType::kDrawIndexedPrimitive || command->type == CommandType::kClear) &&
      (command->type == CommandType::kClear || NdR3D3WritesDs(command->fixed_function_state));
  bool d3_stop = false;
  if (command && (s.d3.pending || (s.d3.compare_due && s.d3.folded)))
    d3_stop = (s.d2.end && command == s.d2.end) ||
              NdR3HandoffStop(NdR3ChainAccess{nullptr, this}.Of(*command), s.d3.stop_keys);
  return NdR3ChainDueTerms(s, command, nd_r3_chain_frame_, d3_compare_before, d3_stop);
}

// B1 D2-2b (gta4_quest_nd_hooks 4): NdR3ChainDue while D3 is idle (not planned, nothing pending, no
// compare due): every term of its result that reads D3 state is false then, d3.stop_at is not written, and
// the only side effect left is e_cur. Otherwise the full function.
inline bool Gta4NativeGraphicsSystem::NdR3ChainDueFast(const NativeCommand* command) const {
  const NdR3ChainState& s = *nd_r3_chain_;
  if (s.d3.planned || s.d3.pending || s.d3.compare_due) [[unlikely]] return NdR3ChainDue(command);
  nd_r3_chain_->e_cur = command;
  return (s.d2.in_window && s.d2.end == command) || (s.d4.in_window && s.d4.end == command) ||
         (s.e_next == command && command && ((nd_r3_chain_frame_ & 8u) || (s.e_discharged && s.e_sample)));
}

// ---------------------------------------------------------------- compare (oracles) ----
namespace {
bool NdR3ChainEnsureCompare(const ui::vulkan::VulkanDevice* device, auto& c, VkDeviceSize size) {
  if (c.failed || !device) return false;
  if (c.buffer && c.capacity >= size) return true;
  const auto& dfn = device->functions();
  const VkDevice d = device->device();
  if (c.mapping) dfn.vkUnmapMemory(d, c.memory);
  if (c.buffer) dfn.vkDestroyBuffer(d, c.buffer, nullptr);
  if (c.memory) dfn.vkFreeMemory(d, c.memory, nullptr);
  c.buffer = VK_NULL_HANDLE;
  c.memory = VK_NULL_HANDLE;
  c.mapping = nullptr;
  c.capacity = 0;
  const VkDeviceSize capacity = (size + (VkDeviceSize(1) << 20) - 1) & ~((VkDeviceSize(1) << 20) - 1);
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = capacity;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  bool ok = dfn.vkCreateBuffer(d, &info, nullptr, &c.buffer) == VK_SUCCESS;
  VkMemoryRequirements requirements{};
  uint32_t type = UINT32_MAX;
  if (ok) {
    dfn.vkGetBufferMemoryRequirements(d, c.buffer, &requirements);
    type = ui::vulkan::util::ChooseHostMemoryType(device->memory_types(), requirements.memoryTypeBits, true);
    ok = type != UINT32_MAX;
  }
  if (ok) {
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = type;
    ok = dfn.vkAllocateMemory(d, &allocate, nullptr, &c.memory) == VK_SUCCESS &&
         dfn.vkBindBufferMemory(d, c.buffer, c.memory, 0) == VK_SUCCESS;
  }
  void* mapping = nullptr;
  if (ok) ok = dfn.vkMapMemory(d, c.memory, 0, VK_WHOLE_SIZE, 0, &mapping) == VK_SUCCESS;
  if (!ok) {
    if (c.buffer) dfn.vkDestroyBuffer(d, c.buffer, nullptr);
    if (c.memory) dfn.vkFreeMemory(d, c.memory, nullptr);
    c.buffer = VK_NULL_HANDLE;
    c.memory = VK_NULL_HANDLE;
    c.failed = true;
    NdLog("nd-r3-oracle: chain readback buffer creation failed (D2/D3/D4 micro-oracles off)");
    return false;
  }
  c.mapping = static_cast<uint8_t*>(mapping);
  c.capacity = capacity;
  c.coherent = (device->memory_types().host_coherent & (1u << type)) != 0;
  NdLog(fmt::format("nd-r3-oracle: chain readback buffer {} MB", capacity >> 20));
  return true;
}
}  // namespace

// Records the readback of images A and B (same format and size, `aspects`) of both eyes into the
// compare buffer, outside any scope; each image goes TRANSFER_SRC and back to `*layout_x`.
// `win` (optional): per-eye areas reported as win / out.
void Gta4NativeGraphicsSystem::NdR3ChainCompare(VkCommandBuffer command_buffer, uint32_t item,
                                               VkImage a, VkImageLayout layout_a,
                                               VkImage b, VkImageLayout layout_b,
                                               VkImageAspectFlags aspects, uint32_t width,
                                               uint32_t height, const VkRect2D* win,
                                               const uint8_t* constant) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Compare& c = s.cmp;
  const auto skip = [&](const char* reason) {
    NdLog(fmt::format("nd-r3-oracle-skip item={} f={} reason={}", kNdR3ChItemNames[item],
                      s.plan_frame, reason));
  };
  if (c.pending) return skip("busy");
  // r3c: `constant` (D4e): image A only, compared with 4 bytes inside `win`.
  if (!a || (!b && !constant) || !width || !height || (constant && !win)) return skip("image");
  if (constant) {
    b = a;
    layout_b = layout_a;
  }
  const uint32_t whiches = constant ? 1u : 2u;
  uint32_t layer_a = 0, layer_b = 0;
  const VkImage ra = quest_stereo::RightEye(a, &layer_a);
  const VkImage rb = constant ? ra : quest_stereo::RightEye(b, &layer_b);
  if (constant) layer_b = layer_a;
  const uint32_t eyes = (ra && rb) ? 2u : 1u;
  // r3c: an image pair without right-eye twins on a stereo frame is not a both-eye sample (D2
  // once "passed" on the mono shadow map with L samples only): not taken.
  if (eyes == 1 && quest_stereo::NdEyeWindowFrame(command_buffer, nullptr) != 0) return skip("mono");
  c.part_count = 0;
  VkDeviceSize total = 0;
  for (uint32_t eye = 0; eye < eyes; ++eye)
    for (uint32_t which = 0; which < whiches; ++which)
      for (const VkImageAspectFlags aspect : {VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT),
                                              VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                              VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)}) {
        if (!(aspects & aspect) || c.part_count >= c.parts.size()) continue;
        NdR3ChainState::Compare::Part& p = c.parts[c.part_count++];
        p.offset = total;
        p.eye = eye;
        p.which = which;
        p.aspect = aspect;
        p.texel = aspect == VK_IMAGE_ASPECT_STENCIL_BIT ? 1u : 4u;
        total = (total + VkDeviceSize(width) * height * p.texel + 255) & ~VkDeviceSize(255);
      }
  if (!NdR3ChainEnsureCompare(s.device, c, total)) return skip("buffer");
  const auto& dfn = s.device->functions();
  const VkImageAspectFlags barrier_aspect =
      (aspects & VK_IMAGE_ASPECT_COLOR_BIT) ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                                            : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT |
                                                                 VK_IMAGE_ASPECT_STENCIL_BIT);
  const VkImage images[2] = {a, b};
  const VkImageLayout layouts[2] = {layout_a, layout_b};
  for (uint32_t which = 0; which < whiches; ++which) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layouts[which], barrier_aspect);
    NdLaBarrier(dfn, command_buffer, images[which], barrier_aspect, layouts[which],
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT,
                sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  }
  for (uint32_t eye = 0; eye < eyes; ++eye) {
    for (uint32_t which = 0; which < whiches; ++which) {
      std::array<VkBufferImageCopy, 3> regions{};
      uint32_t count = 0;
      for (uint32_t i = 0; i < c.part_count; ++i) {
        const auto& p = c.parts[i];
        if (p.eye != eye || p.which != which) continue;
        VkBufferImageCopy& r = regions[count++];
        r.bufferOffset = p.offset;
        r.imageSubresource = {p.aspect, 0, eye ? (which ? layer_b : layer_a) : 0u, 1};
        r.imageExtent = {width, height, 1};
      }
      const VkImage image = eye ? (which ? rb : ra) : images[which];
      if (count)
        dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   c.buffer, count, regions.data());
    }
  }
  for (uint32_t which = 0; which < whiches; ++which) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layouts[which], barrier_aspect);
    NdLaBarrier(dfn, command_buffer, images[which], barrier_aspect,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layouts[which], VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT,
                sync.access | VK_ACCESS_SHADER_READ_BIT);
  }
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = c.buffer;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                           0, 0, nullptr, 1, &host, 0, nullptr);
  c.pending = true;
  c.slot = s.slot;
  c.latch = s.latch;
  c.frame = s.plan_frame;
  c.item = item;
  c.width = width;
  c.height = height;
  c.eyes = eyes;
  c.win_valid = win != nullptr;
  if (win) {
    c.win[0] = win[0];
    c.win[1] = win[1];
  }
  c.constant = constant != nullptr;
  c.neg = false;  // (S9: set by NdR3D4Compare for its control)
  if (constant) std::memcpy(c.constant_bytes.data(), constant, 4);
  ++s.counters[item][kNdR3ChSampled];
}

void Gta4NativeGraphicsSystem::NdR3ChainOnSlotCompleted(uint32_t slot) {
  if (!nd_r3_chain_) return;
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Compare& c = s.cmp;
  if (!c.pending || slot != c.slot || s.latch == c.latch || !c.mapping || !s.device) return;
  c.pending = false;
  if (!c.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = c.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  for (uint32_t eye = 0; eye < c.eyes; ++eye) {
    uint64_t px = uint64_t(c.width) * c.height, diff = 0, win_diff = 0, depth_diff = 0, st_diff = 0;
    if (c.constant) {
      // r3c D4e: every texel of A inside the eye's area must be the constant (RGBA8).
      const VkRect2D& w = c.win[eye];
      const NdR3ChainState::Compare::Part* pa = nullptr;
      for (uint32_t i = 0; i < c.part_count; ++i)
        if (c.parts[i].eye == eye && c.parts[i].which == 0) pa = &c.parts[i];
      uint64_t inside = 0;
      std::string first;
      for (int32_t y = std::max(w.offset.y, 0); pa && y < w.offset.y + int32_t(w.extent.height) &&
                                                 y < int32_t(c.height); ++y)
        for (int32_t x = std::max(w.offset.x, 0); x < w.offset.x + int32_t(w.extent.width) &&
                                                   x < int32_t(c.width); ++x) {
          ++inside;
          const uint8_t* t = c.mapping + pa->offset + (uint64_t(y) * c.width + uint64_t(x)) * 4u;
          if (std::memcmp(t, c.constant_bytes.data(), 4) == 0) continue;
          ++win_diff;
          if (first.empty()) {
            uint32_t v = 0;
            std::memcpy(&v, t, 4);
            first = fmt::format("{},{}:{:08X}", x, y, v);
          }
        }
      uint32_t want = 0;
      std::memcpy(&want, c.constant_bytes.data(), 4);
      NdLog(fmt::format("nd-r3-oracle item={} f={} eye={} px={} full_diff={} win_diff={} out_diff=n/a "
                        "depth_diff=0 st_diff=0 want={:08X} win={},{},{},{} first={}",
                        kNdR3ChItemNames[c.item < kNdR3ChItems ? c.item : 0], c.frame,
                        eye ? "R" : "L", inside, win_diff, win_diff, want, w.offset.x, w.offset.y,
                        w.offset.x + int32_t(w.extent.width), w.offset.y + int32_t(w.extent.height),
                        first.empty() ? "-" : first));
      continue;
    }
    std::vector<uint8_t> differs(size_t(px), 0);
    std::string first;
    for (uint32_t i = 0; i < c.part_count; ++i) {
      const auto& pa = c.parts[i];
      if (pa.eye != eye || pa.which != 0) continue;
      const NdR3ChainState::Compare::Part* pb = nullptr;
      for (uint32_t j = 0; j < c.part_count; ++j)
        if (c.parts[j].eye == eye && c.parts[j].which == 1 && c.parts[j].aspect == pa.aspect) pb = &c.parts[j];
      if (!pb) continue;
      const uint8_t* A = c.mapping + pa.offset;
      const uint8_t* B = c.mapping + pb->offset;
      for (uint64_t t = 0; t < px; ++t) {
        if (std::memcmp(A + t * pa.texel, B + t * pa.texel, pa.texel) == 0) continue;
        differs[t] = 1;
        if (pa.aspect == VK_IMAGE_ASPECT_DEPTH_BIT) ++depth_diff;
        if (pa.aspect == VK_IMAGE_ASPECT_STENCIL_BIT) ++st_diff;
        if (first.empty()) {
          uint32_t va = 0, vb = 0;
          std::memcpy(&va, A + t * pa.texel, pa.texel);
          std::memcpy(&vb, B + t * pa.texel, pa.texel);
          first = fmt::format("{},{}:{:X}/{:X}", t % c.width, t / c.width, va, vb);
        }
      }
    }
    const VkRect2D& w = c.win[eye];
    uint64_t ring1 = 0, ring4 = 0;  // S9 (D4): differences just outside the area (NdR3RingDistance)
    for (uint64_t t = 0; t < px; ++t) {
      if (!differs[t]) continue;
      ++diff;
      const int32_t x = int32_t(t % c.width), y = int32_t(t / c.width);
      if (!c.win_valid) continue;
      const uint32_t d = NdR3RingDistance(x, y, w.offset.x, w.offset.y, w.offset.x + int32_t(w.extent.width),
                                          w.offset.y + int32_t(w.extent.height));
      if (d == 0) ++win_diff;
      if (d == 1) ++ring1;
      if (d >= 1 && d <= 4) ++ring4;
    }
    // D4's line ends with the ring counts and a verdict (inside the areas; the control needs DIFF).
    const std::string d4_tail =
        c.item == 2 && c.win_valid
            ? fmt::format(" ring1={} ring4={} win={},{},{},{} neg={} verdict={}", ring1, ring4, w.offset.x,
                          w.offset.y, w.offset.x + int32_t(w.extent.width), w.offset.y + int32_t(w.extent.height),
                          c.neg ? 1 : 0, NdR3D4Verdict(win_diff, c.neg))
            : std::string();
    NdLog(fmt::format("nd-r3-oracle item={} f={} eye={} px={} full_diff={} win_diff={} out_diff={} "
                      "depth_diff={} st_diff={} first={}{}",
                      kNdR3ChItemNames[c.item < kNdR3ChItems ? c.item : 0], c.frame, eye ? "R" : "L",
                      px, diff, c.win_valid ? std::to_string(win_diff) : std::string("n/a"),
                      c.win_valid ? std::to_string(diff - win_diff) : std::string("n/a"), depth_diff,
                      st_diff, first.empty() ? "-" : first, d4_tail));
  }
}

// --------------------------------------------------------------------------- D2 / D4 ----
// RecordResolve, kCopy branch before its barriers. True: the copy is not recorded (the caller
// commits the content state and records the resolve's clears).
bool Gta4NativeGraphicsSystem::NdR3D2AtResolve(VkCommandBuffer command_buffer,
                                              const NativeCommand& command,
                                              NativeSurfaceImage& source,
                                              NativeTextureImage& destination, bool full) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Rename& r = s.d2;
  if (!(nd_r3_chain_frame_ & 1u) || !r.planned || r.start != &command) return false;
  const auto& dfn = s.device->functions();
  // `full`: the old copy would copy the whole image 1:1 (offsets 0, extents = both images) - the
  // payment copy (full extent) and G's texels are then exactly the old copy's.
  const bool match = full && &source == r.surface && source.resource.image == r.image &&
                     &destination == r.texture && source.aspect_content.Has(destination.aspect) &&
                     source.width == destination.width && source.height == destination.height;
  // An old-path frame of R3 (oracle / diagnostic / probe frames, g_nd_r3.old_path): the copy is
  // recorded as today (no debt); the draws prepared against G's views read G, unchanged in the
  // window - exact either way.
  const bool old_path = g_nd_r3.old_path;
  // Debt (b) bookkeeping (what a payment copies).
  NdR3ChainState::DebtB& b = s.debt_b;
  b.g = &source;
  b.g_image = source.resource.image;
  b.g_lifetime = source.lifetime_id;
  b.t = &destination;
  b.t_generation = r.texture_generation;
  b.t_image = destination.resource.image;
  b.stencil = (destination.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) &&
              (destination.packed_stencil_view || REXCVAR_GET(gta4_quest_depth_copy_stencil));
  // An older debt for this texture is superseded by this resolve (it overwrites T fully).
  NdR3DebtSupersede(kNdR3DebtB);
  if (!match) {
    // The draws were prepared against G's view: G must hold the resolve's content. Record the
    // old copy and keep G readable; a different content source is a broken plan (counted).
    ++s.counters[0][kNdR3ChBroken];
    NdLog(fmt::format("nd-r3/chain: d2 broken f={} (content source / image changed)", s.plan_frame));
  }
  if (!match || r.sample || old_path) {
    // (r3c: `sampled` is counted once, by NdR3ChainCompare when the readback is recorded.)
    if (old_path && match && !r.sample) ++s.counters[0][kNdR3ChFallback];
    NdR3DebtSet(kNdR3DebtB, &NdR3ChainPayThunk, this, s.plan_frame);
    NdR3PayDebts(command_buffer, 1u << kNdR3DebtB, kNdR3PayWriter);
  }
  r.in_window = true;  // (after the payment above: NdR3ChainPay counts a payment inside as broken)
  // G becomes the readers' sampled image (the copy's source transition, to the sampled layout).
  const NativeImageLayoutSynchronization gs = ImageLayoutSynchronization(source.layout, source.aspect);
  NdLaBarrier(dfn, command_buffer, source.resource.image, source.aspect, source.layout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, gs.stages, gs.access,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  source.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  if (match && !r.sample && !old_path) {
    r.skipped = true;
    NdR3DebtSet(kNdR3DebtB, &NdR3ChainPayThunk, this, s.plan_frame);
    ++s.counters[0][kNdR3ChApplied];
    // The skipped copy consumed G (its source); the readers consume 805's own view (their
    // quest_sampled_views), so a later payment copy into 805 is never dead-skipped.
    if (s.gviews.depth) quest_stereo::NoteSampledViews(command_buffer, &s.gviews.depth, 1);
  }
  return true;
}

// RecordResolve, kConvert branch before the conversion calls (D4).
bool Gta4NativeGraphicsSystem::NdR3D4AtResolve(VkCommandBuffer command_buffer,
                                              const NativeCommand& command,
                                              NativeSurfaceImage& source,
                                              NativeTextureImage& destination,
                                              const NdR3RcArgs& args, bool plain) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Rename& r = s.d4;
  if (!(nd_r3_chain_frame_ & 4u) || !r.planned || r.start != &command) return false;
  const auto& dfn = s.device->functions();
  NdR3DebtSupersede(kNdR3DebtD);
  NdR3ChainState::DebtD& d = s.debt_d;
  d.source_cleared = false;
  d.s = &source;
  d.s_image = source.resource.image;
  d.s_lifetime = source.lifetime_id;
  d.t = &destination;
  d.t_generation = r.texture_generation;
  d.t_image = destination.resource.image;
  {
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = destination.resource.view;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea.extent = {destination.width, destination.height};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &attachment;
    d.treatment = quest_stereo::GetScopeTreatment(command_buffer, info);
  }
  s.rc = args;
  r.in_window = true;
  r.whole = d.treatment.kind != 1 ||
            (d.treatment.left_area.extent.width >= destination.width &&
             d.treatment.left_area.extent.height >= destination.height &&
             d.treatment.right_area.extent.width >= destination.width &&
             d.treatment.right_area.extent.height >= destination.height);
  const bool match = plain && &source == r.surface && source.resource.image == r.image &&
                     source.resource.view == r.view && &destination == r.texture &&
                     !d.treatment.dead_skip && !d.treatment.multiview;
  if (!match) {
    ++s.counters[2][kNdR3ChBroken];
    NdLog(fmt::format("nd-r3/chain: d4 broken f={} (source / view / shape changed)", s.plan_frame));
  }
  // An old-path frame of R3 (g_nd_r3.old_path): the conversion runs as today, the draws prepared
  // against RT0's view read RT0, equal in the window (as on a sampled frame).
  if (!match || r.sample || g_nd_r3.old_path) {
    if (!r.sample && match) ++s.counters[2][kNdR3ChFallback];
    return false;  // the conversion runs as today (it leaves RT0 SHADER_READ_ONLY: sampled)
  }
  const NativeImageLayoutSynchronization ss = ImageLayoutSynchronization(source.layout, source.aspect);
  NdLaBarrier(dfn, command_buffer, source.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, source.layout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, ss.stages, ss.access,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  source.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  // The skipped conversion's host descriptor set sampled RT0 (consumed it).
  quest_stereo::NoteSampledViews(command_buffer, &source.resource.view, 1);
  r.skipped = true;
  NdR3DebtSet(kNdR3DebtD, &NdR3ChainPayThunk, this, s.plan_frame);
  ++s.counters[2][kNdR3ChApplied];
  return true;
}

// The record loop, after RecordResolve returned `recorded` for `command`: a resolve into a
// texture that carries a debt from an EARLIER frame rewrote it (old path copy / conversion):
// the debt is superseded (the plan decided no reader precedes it, else it was paid at start).
void Gta4NativeGraphicsSystem::NdR3ChainAfterResolve(VkCommandBuffer command_buffer,
                                                    const NativeCommand& command, bool recorded,
                                                    uint32_t submitted_frame) {
  if (!nd_r3_chain_ || !command.resolve_destination) return;
  NdR3ChainState& s = *nd_r3_chain_;
  // S9 negative control: the window-end resolve (P7: swap + colour clear of I0, not deferred) is
  // recorded; I0 (in its holder now) against 807 must differ inside the conversion's areas.
  if (s.d4_neg_after == &command) [[unlikely]] {
    s.d4_neg_after = nullptr;
    NdR3D4Compare(command_buffer, true);
  }
  // A planned rename whose resolve did not reach its hook (another operation, content not
  // available, a failure): the draws prepared after it sample the source image anyway.
  for (NdR3ChainState::Rename* r : {&s.d2, &s.d4}) {
    if (!(nd_r3_chain_frame_ & (r == &s.d2 ? 1u : 4u)) || !r->planned || r->start != &command)
      continue;
    if (!r->in_window) {
      ++s.counters[r == &s.d2 ? 0 : 2][kNdR3ChBroken];
      NdLog(fmt::format("nd-r3/chain: {} broken f={} (the resolve took another path)",
                        r == &s.d2 ? "d2" : "d4", submitted_frame));
    }
  }
  // A rename's source sampled through its views must stay SHADER_READ_ONLY in the window: a
  // resolve reading it (another destination) left it TRANSFER_SRC / elsewhere. Outside any scope.
  // (r3c: D4's source is I0 wherever it is now - a swap moves it with its layout.)
  for (NdR3ChainState::Rename* r : {&s.d2, &s.d4}) {
    if (!r->in_window) continue;  // (the draws were prepared against its views)
    VkImage image = VK_NULL_HANDLE;
    VkImageLayout* layout = nullptr;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, sync_aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    if (r == &s.d2) {
      NativeSurfaceImage* src = s.debt_b.g;
      if (!src || src->resource.image != r->image) continue;
      image = src->resource.image;
      layout = &src->layout;
      aspect = sync_aspect = src->aspect;
    } else {
      NativeSurfaceImage* hs = nullptr;
      NativeTextureImage* ht = nullptr;
      if (!NdR3D4Holder(r->image, &hs, &ht)) continue;
      image = r->image;
      layout = hs ? &hs->layout : &ht->layout;
    }
    if (*layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || !s.device) continue;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(*layout, sync_aspect);
    NdLaBarrier(s.device->functions(), command_buffer, image, aspect, *layout,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages, sync.access,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    *layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  }
  if (!recorded) return;
  // An older debt on the destination is superseded only when this resolve really rewrote it
  // (committed this frame: a "preserved" resolve - source content unavailable - returns true
  // without writing the texture).
  const uint64_t generation = command.resolve_destination->generation;
  const auto rewritten = [&](NativeTextureImage* t) {
    const auto entry = native_texture_images_.find(generation);
    return t && entry != native_texture_images_.end() && entry->second.get() == t &&
           t->content.last_resolved_frame == submitted_frame;
  };
  // Not rewritten: the frame start relied on this resolve and the source has been written since
  // (the debt cannot be paid exactly any more) - LOST, counted.
  for (const uint32_t debt : {uint32_t(kNdR3DebtB), uint32_t(kNdR3DebtD)}) {
    NativeTextureImage* t = debt == kNdR3DebtB ? s.debt_b.t : s.debt_d.t;
    const uint64_t t_generation = debt == kNdR3DebtB ? s.debt_b.t_generation : s.debt_d.t_generation;
    if (!NdR3DebtOpen(debt) || t_generation != generation ||
        g_nd_r3_debts.since_frame[debt] == submitted_frame)
      continue;
    if (rewritten(t)) {
      NdR3DebtSupersede(debt);
    } else {
      g_nd_r3_debts.open &= ~(1u << debt);
      ++g_nd_r3_debts.lost[debt];
      NdLog(fmt::format("nd-r3/chain: debt {} LOST f={} (the superseding resolve did not rewrite "
                        "the texture)", kNdR3DebtNames[debt], submitted_frame));
    }
  }
}

// A host reader of `texture` (the packed-depth alias, the depth handoff): inside D2's rename
// it samples G (returns G's depth view, or stencil view with `stencil`, and *g = G); outside it
// pays an open debt (b) on this texture first (observer) and returns `view`.
VkImageView Gta4NativeGraphicsSystem::NdR3D2SampledView(VkCommandBuffer command_buffer,
                                                       NativeTextureImage& texture,
                                                       VkImageView view, bool stencil,
                                                       NativeSurfaceImage** g) {
  if (g) *g = nullptr;
  if (!nd_r3_chain_) return view;
  NdR3ChainState& s = *nd_r3_chain_;
  if ((nd_r3_chain_frame_ & 1u) && s.d2.in_window && s.d2.texture == &texture &&
      (s.d2.skipped || s.d2.sample)) {
    // The old copy left 805's stencil alone when it did not copy it (no packed stencil view yet,
    // gta4_quest_depth_copy_stencil off): the reader keeps 805's own stencil view then.
    if (stencil && !s.debt_b.stencil) return view;
    NativeSurfaceImage* gs = s.debt_b.g;
    // The reader's descriptor says SHADER_READ_ONLY: G must be there (outside any scope here).
    if (gs && gs->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && s.device) {
      const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(gs->layout, gs->aspect);
      NdLaBarrier(s.device->functions(), command_buffer, gs->resource.image, gs->aspect, gs->layout,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages, sync.access,
                  VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_SHADER_READ_BIT);
      gs->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    if (g) *g = gs;
    return stencil ? s.gviews.stencil : s.gviews.depth;
  }
  if (NdR3DebtOpen(kNdR3DebtB) && s.debt_b.t == &texture) {
    // Outside a recorded stereo frame (the prepare-time alias refresh, before quest_stereo::
    // BeginFrame) a payment copy would not be repeated on the right eye's twins: the reader takes
    // G's views instead (G is unchanged since the resolve that opened the debt: no recorded
    // command in between), which is exact without a copy.
    if (!nd_r3_chain_recording_ && s.gviews.depth && s.gviews.image == s.debt_b.g_image &&
        s.debt_b.g && s.debt_b.g->resource.image == s.debt_b.g_image) {
      if (g) *g = s.debt_b.g;
      return stencil ? s.gviews.stencil : s.gviews.depth;
    }
    NdR3PayDebts(command_buffer, 1u << kNdR3DebtB, kNdR3PayObserver);
  }
  return view;
}

// (nd_r3_plan.inc NdR3DebtScope): a scope is about to begin after ps41's transparent scope (which
// moved G to the attachment layout) and does not attach G: inside D2's window the readers'
// descriptors of G's view say SHADER_READ_ONLY - G goes back there (outside any scope, as
// NdR3ChainAfterResolve does after a resolve reading G). True: a barrier was recorded.
bool Gta4NativeGraphicsSystem::NdR3D2InWindow() const {
  return nd_r3_chain_ && (nd_r3_chain_frame_ & 1u) && nd_r3_chain_->d2.in_window;
}
bool Gta4NativeGraphicsSystem::NdR3D2RestoreG(VkCommandBuffer command_buffer) {
  if (!nd_r3_chain_ || !(nd_r3_chain_frame_ & 1u)) return false;
  NdR3ChainState& s = *nd_r3_chain_;
  NativeSurfaceImage* gs = s.debt_b.g;
  if (!s.d2.in_window || !gs || !s.device || gs->resource.image != s.d2.image ||
      gs->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    return false;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(gs->layout, gs->aspect);
  NdLaBarrier(s.device->functions(), command_buffer, gs->resource.image, gs->aspect, gs->layout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages, sync.access,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  gs->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  return true;
}

// ------------------------------------------------------------------------------ D3 ----
VkPipeline Gta4NativeGraphicsSystem::NdR3D3Pipeline(VkFormat color, VkFormat depth,
                                                   VkSampleCountFlagBits samples) {
  NdR3ChainState& s = *nd_r3_chain_;
  // (r3c: a failed creation is cached as VK_NULL_HANDLE and logged once, not retried per frame.)
  for (const auto& p : s.d3_pipelines)
    if (p.color == color && p.depth == depth && p.samples == samples) return p.pipeline;
  const auto failed = [&](const char* why) {
    s.d3_pipelines.push_back({color, depth, samples, VK_NULL_HANDLE});
    NdLog(fmt::format("nd-r3/chain: d3 pipeline creation failed ({}) color={} depth={} samples={}",
                      why, uint32_t(color), uint32_t(depth), uint32_t(samples)));
    return VkPipeline(VK_NULL_HANDLE);
  };
  if (!s.device || !resolve_conversion_pipeline_layout_) return VK_NULL_HANDLE;
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  // The scene depth handoff pipeline of GetOrCreateFullscreenPipeline, with P11's colour
  // attachment (write mask 0, no blending) added to its rendering formats.
  VkShaderModule vs = gpu_labels::CreateShader(s.device, fullscreen_cw_vs, sizeof(fullscreen_cw_vs),
                                               "GTA4/fullscreen_cw_vs");
  VkShaderModule ps = gpu_labels::CreateShader(s.device, gta4_native_scene_depth_handoff_ps,
                                               sizeof(gta4_native_scene_depth_handoff_ps),
                                               "GTA4/scene-depth-handoff-p11");
  if (!vs || !ps) {
    if (vs) dfn.vkDestroyShaderModule(device, vs, nullptr);
    if (ps) dfn.vkDestroyShaderModule(device, ps, nullptr);
    return failed("shader module");
  }
  std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
  stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = ps;
  stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport_state.viewportCount = 1;
  viewport_state.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rasterization.polygonMode = VK_POLYGON_MODE_FILL;
  rasterization.cullMode = VK_CULL_MODE_NONE;
  rasterization.frontFace = VK_FRONT_FACE_CLOCKWISE;
  rasterization.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = samples;
  multisample.sampleShadingEnable = samples != VK_SAMPLE_COUNT_1_BIT;
  multisample.minSampleShading = 1.0f;
  VkPipelineColorBlendAttachmentState blend{};
  blend.colorWriteMask = 0;
  VkPipelineColorBlendStateCreateInfo color_blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  color_blend.attachmentCount = 1;
  color_blend.pAttachments = &blend;
  VkPipelineDepthStencilStateCreateInfo depth_stencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth_stencil.depthTestEnable = VK_TRUE;
  depth_stencil.depthWriteEnable = VK_TRUE;
  depth_stencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  depth_stencil.stencilTestEnable = VK_TRUE;
  depth_stencil.front = SceneDepthHandoffStencilState();
  depth_stencil.back = depth_stencil.front;
  const std::array<VkDynamicState, 2> dynamic_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic_state{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic_state.dynamicStateCount = uint32_t(dynamic_states.size());
  dynamic_state.pDynamicStates = dynamic_states.data();
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = &color;
  rendering.depthAttachmentFormat = depth;
  rendering.stencilAttachmentFormat = depth;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.pNext = &rendering;
  info.stageCount = uint32_t(stages.size());
  info.pStages = stages.data();
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &input_assembly;
  info.pViewportState = &viewport_state;
  info.pRasterizationState = &rasterization;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth_stencil;
  info.pColorBlendState = &color_blend;
  info.pDynamicState = &dynamic_state;
  info.layout = resolve_conversion_pipeline_layout_;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult result =
      dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &info, nullptr, &pipeline);
  dfn.vkDestroyShaderModule(device, ps, nullptr);
  dfn.vkDestroyShaderModule(device, vs, nullptr);
  if (result != VK_SUCCESS) return failed("vkCreateGraphicsPipelines");
  s.d3_pipelines.push_back({color, depth, samples, pipeline});
  return pipeline;
}

// G (the image the handoff descriptor names under D2's rename, Handoff::g_surface) to the
// descriptor's SHADER_READ_ONLY layout, outside any scope (the late P8, the fold's scope begin).
// Returns G's layout before (SHADER_READ_ONLY: nothing recorded). A free template (no member
// declaration in graphics_system.h).
template <typename Functions, typename Surface>
VkImageLayout NdR3D3GToSampled(const Functions& dfn, VkCommandBuffer command_buffer, Surface* g) {
  if (!g || g->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  const VkImageLayout before = g->layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(before, g->aspect);
  NdLaBarrier(dfn, command_buffer, g->resource.image, g->aspect, before,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages, sync.access,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  g->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  return before;
}

// RecordDepthSurfaceHandoff, attachment path, after its descriptor write and barriers: defer
// the scope into P11. True: nothing more is recorded (the caller makes today's claims).
bool Gta4NativeGraphicsSystem::NdR3D3Defer(VkCommandBuffer command_buffer,
                                          const NativeCommand& command,
                                          NativeSurfaceImage& destination, VkDescriptorSet set,
                                          uint32_t float24) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Handoff& h = s.d3;
  if (!(nd_r3_chain_frame_ & 2u) || !h.planned || h.h != &command || h.pending) return false;
  h.destination = &destination;
  h.destination_view = destination.resource.view;
  h.format = destination.format;
  h.samples = destination.samples;
  h.width = destination.width;
  h.height = destination.height;
  h.set = set;
  h.float24 = float24;
  // r3d: the descriptor written at H names G's view while D2's rename is open (NdR3D2SampledView).
  h.g_surface = s.d2.in_window ? s.d2.surface : nullptr;
  h.dst_handle = destination.descriptor.handle;
  VkRenderingAttachmentInfo ds{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  ds.imageView = destination.resource.view;
  ds.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea.extent = {destination.width, destination.height};
  info.layerCount = 1;
  info.pDepthAttachment = &ds;
  info.pStencilAttachment = &ds;
  h.treatment = quest_stereo::GetScopeTreatment(command_buffer, info);
  // (An R3 old-path frame - oracle / diagnostic / probe, g_nd_r3.old_path - records today's P8.)
  if (h.treatment.dead_skip || h.treatment.multiview || g_nd_r3.old_path) {
    ++s.counters[1][kNdR3ChFallback];
    h.decision = h.treatment.dead_skip   ? kNdR3D3FbDead
                 : h.treatment.multiview ? kNdR3D3FbMultiview
                                         : kNdR3D3FbOldPath;
    ++s.d3_fallback[h.decision];
    h.sample = false;
    h.planned = false;  // today's P8 runs; P11 loads as today
    return false;
  }
  if (h.sample) return false;  // P8 runs as today; NdR3D3AfterOldHandoff seeds the scratch
  h.pending = true;
  return true;
}

// The old P8 of a sampled frame was recorded: copy d810 into the scratch d810' (consumed
// first: dead skip), then fold anyway (P11 clears and redraws d810).
void Gta4NativeGraphicsSystem::NdR3D3AfterOldHandoff(VkCommandBuffer command_buffer,
                                                    NativeSurfaceImage& destination) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Handoff& h = s.d3;
  if (!(nd_r3_chain_frame_ & 2u) || !h.sample || h.pending || h.destination != &destination) return;
  const auto& dfn = s.device->functions();
  nd_dr::Image& z = s.d3_scratch;
  if (z.image && (z.width != destination.width || z.height != destination.height ||
                  z.format != destination.format))
    nd_dr::DestroyImage(s.device, z);
  if (!z.image && !s.d3_scratch_failed &&
      !nd_dr::CreateImage(s.device, destination.format,
                          VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
                          destination.width, destination.height, z)) {
    s.d3_scratch_failed = true;
    NdLog("nd-r3-oracle: d3 scratch creation failed (D3 micro-oracle off)");
  }
  h.pending = true;  // fold in P11 as on any frame
  // (A compare still in flight owns the readback buffer, ConsumeTexel's target: skip the sample.)
  if (!z.image || s.cmp.pending || !NdR3ChainEnsureCompare(s.device, s.cmp, 256)) {
    h.sample = false;
    return;
  }
  nd_dr::ConsumeTexel(dfn, command_buffer, z, s.cmp.buffer, 0);
  nd_dr::Seed(dfn, command_buffer, destination.resource.image, destination.layout,
              kNdLaDepthStages, kNdLaDepthAccess, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, z);
  h.compare_due = true;
}

// Draw path, P11's scope begin (attachments final, before vkCmdBeginRendering). True: d810's
// load ops are CLEAR (0, 0x80); the caller skips the implicit-clear claims and calls NdR3D3Draw
// right after vkCmdBeginRendering.
bool Gta4NativeGraphicsSystem::NdR3D3AtScopeBegin(VkCommandBuffer command_buffer,
                                                 const NativeCommand* command,
                                                 const NativeRenderingTarget& target,
                                                 VkRenderingAttachmentInfo& depth,
                                                 VkRenderingAttachmentInfo& stencil,
                                                 const VkRenderingInfo& info, bool plain) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Handoff& h = s.d3;
  // r3d diagnostics: which window commands began scopes (flags 2 / 4 / 8, log frames only).
  if (h.planned) {
    if (command == h.p11) h.p11_hook = true;
    if (h.log)
      for (size_t k = 0; k < s.d3_window.size(); ++k)
        if (s.d3_window[k] == command) {
          s.d3_window_flags[k] |= uint8_t(
              2u |
              (target.depth_stencil_attachment_active && target.depth_surface == h.destination ? 4u
                                                                                              : 0u) |
              (h.pending ? 8u : 0u));
          break;
        }
  }
  // r3d: the D3 micro-oracle compare right after the folded scope ended (this hook runs outside
  // any scope, before the next scope's vkCmdBeginRendering; the compare restores d810's layout).
  if (h.compare_due && h.folded && !h.armed) {
    h.compare_due = false;
    if (h.destination && s.d3_scratch.image)
      NdR3ChainCompare(command_buffer, 1, h.destination->resource.image, h.destination->layout,
                       s.d3_scratch.image, s.d3_scratch.layout,
                       VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, h.width, h.height,
                       nullptr);
  }
  if (!h.pending) return false;
  ++s.d3x[kNdR3D3xHooks];
  ++h.hooks_pending;
  if (!target.depth_stencil_attachment_active || target.depth_surface != h.destination) {
    // r3d: a scope attaching the G image the handoff descriptor samples (D2's rename open at H)
    // would write G before the fold: today's P8 now (no scope is open here). (The planner's
    // horizon already ends at a draw attaching G; this guards the record side.)
    if (h.g_surface && target.depth_stencil_attachment_active && target.depth_surface == h.g_surface) {
      ++s.counters[1][kNdR3ChFallback];
      ++s.d3_fallback[kNdR3D3FbOtherScope];
      ++s.d3x[kNdR3D3xGFlush];
      h.opener = command;
      h.decision = kNdR3D3FbOtherScope;
      NdR3D3Flush(command_buffer);
    }
    return false;
  }
  // r3d: the FIRST scope attaching the handoff's destination after H is the fold point, whichever
  // command begins it (r3c required the planned P11 pointer: a P11 the recorder never begins a
  // scope for - dropped before the scope begin - left the handoff pending until `check`, the end
  // of P11's planned run, before the real opener ps27: f_check on every frame). Exact up to the
  // plan's horizon (nd_r3_chain_plan.h NdR3PlanHandoff); NdR3ChainBeforeCommand flushes there.
  ++s.d3x[command == h.p11 ? kNdR3D3xOpenP11 : kNdR3D3xOpenOther];
  h.opener = command;
  const bool shape = plain && target.depth_stencil_attachment_active &&
                     target.depth_surface == h.destination && depth.imageView == h.destination_view &&
                     info.pStencilAttachment && info.colorAttachmentCount == 1 &&
                     info.pColorAttachments && info.pColorAttachments[0].imageView &&
                     target.samples == h.samples;
  if (!shape && s.d3_shape_logs < 4) {
    // r3c: which part of the shape failed (first few only).
    ++s.d3_shape_logs;
    NdLog(fmt::format("nd-r3/chain: d3 shape f={} plain={} active={} surface={} view={} stencil={} "
                      "colors={} color_view={} samples={}/{}",
                      s.plan_frame, plain ? 1 : 0, target.depth_stencil_attachment_active ? 1 : 0,
                      target.depth_surface == h.destination ? 1 : 0,
                      depth.imageView == h.destination_view ? 1 : 0, info.pStencilAttachment ? 1 : 0,
                      info.colorAttachmentCount,
                      info.colorAttachmentCount && info.pColorAttachments &&
                              info.pColorAttachments[0].imageView
                          ? 1
                          : 0,
                      uint32_t(target.samples), uint32_t(h.samples)));
  }
  // Same window / kind (SameScopeTreatment) and the same rate-map status (P8 and P11 have the
  // same FoveationFor status at every VRS level; checked, not assumed).
  const quest_stereo::ScopeTreatment p11 = shape ? quest_stereo::GetScopeTreatment(command_buffer, info)
                                                 : quest_stereo::ScopeTreatment{};
  // r3e: ScopeTreatment::foveated is the LEFT scope's status; the right eye of a foveated P11
  // matches P8's only when its replay copies the left scope's map (planner refusal; re-checked
  // here: the flag is hot-reloadable).
  const bool same = shape && quest_stereo::SameScopeTreatment(h.treatment, p11) &&
                    h.treatment.foveated == p11.foveated &&
                    (!p11.foveated || quest_stereo::NdRightFsrFromLeft());
  VkPipeline pipeline = same ? NdR3D3Pipeline(target.color_formats[0], h.format, h.samples) : VK_NULL_HANDLE;
  if (!pipeline) {
    const uint32_t why = !shape ? kNdR3D3FbShape : !same ? kNdR3D3FbTreatment : kNdR3D3FbPipeline;
    ++s.counters[1][kNdR3ChFallback];
    ++s.d3_fallback[why];
    h.decision = why;
    NdR3D3Flush(command_buffer);  // outside any scope here: today's P8, late
    return false;
  }
  // the fold's draw samples G's view (D2) inside this scope: G in the descriptor's layout
  // before the scope begins (no-op normally: nothing in (H, horizon) moves G; G is never one of
  // this scope's attachments - it attaches d810 as its depth-stencil).
  if (h.g_surface && h.g_surface != target.depth_surface)
    NdR3D3GToSampled(s.device->functions(), command_buffer, h.g_surface);
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depth.clearValue.depthStencil = {0.0f, 0};
  stencil.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  stencil.clearValue.depthStencil = {0.0f, kForwardEmptySceneStencil};
  h.pending = false;
  h.armed = true;
  h.folded = true;
  h.pipeline = pipeline;
  h.decision = kNdR3D3Folded;
  // r3d: the oracle reference (today's P8 into d810') equals d810 after this scope only while no
  // draw writes depth-stencil: an opener that may write it is not compared.
  if (h.compare_due && command && NdR3D3WritesDs(command->fixed_function_state)) {
    h.compare_due = false;
    NdLog(fmt::format("nd-r3-oracle-skip item=d3 f={} reason=opener_ds_write", s.plan_frame));
  }
  ++s.counters[1][kNdR3ChApplied];
  return true;
}

void Gta4NativeGraphicsSystem::NdR3D3Draw(VkCommandBuffer command_buffer) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Handoff& h = s.d3;
  if (!h.armed) return;
  h.armed = false;
  const auto& dfn = s.device->functions();
  const VkPipeline pipeline = h.pipeline;
  const VkViewport viewport{0.0f, 0.0f, float(h.width), float(h.height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {h.width, h.height}};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              resolve_conversion_pipeline_layout_, 0, 1, &h.set, 0, nullptr);
  dfn.vkCmdPushConstants(command_buffer, resolve_conversion_pipeline_layout_,
                         VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(h.float24), &h.float24);
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, "depth-handoff-p11");
#endif
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
}

// Today's P8, recorded late (outside any scope): the pending handoff could not fold.
void Gta4NativeGraphicsSystem::NdR3D3Flush(VkCommandBuffer command_buffer) {
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::Handoff& h = s.d3;
  if (!h.pending) return;
  h.pending = false;
  const auto& dfn = s.device->functions();
  const VkPipeline pipeline = GetOrCreateFullscreenPipeline(
      h.format, NativeResolveConversionPipeline::Kind::kSceneDepthHandoff, h.samples);
  if (!pipeline || !h.destination) {
    NdLog("nd-r3/chain: d3 flush failed (no pipeline): d810 not handed off");
    ++s.counters[1][kNdR3ChBroken];
    return;
  }
  VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depth.imageView = h.destination_view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depth.clearValue.depthStencil = {0.0f, 0};
  VkRenderingAttachmentInfo stencil = depth;
  stencil.clearValue.depthStencil = {0.0f, kForwardEmptySceneStencil};
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea.extent = {h.width, h.height};
  info.layerCount = 1;
  info.pDepthAttachment = &depth;
  info.pStencilAttachment = &stencil;
  // The destination's layout is still the one the handoff barrier left (nothing touched d810).
  if (h.destination->layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
    const NativeImageLayoutSynchronization sync =
        ImageLayoutSynchronization(h.destination->layout, h.destination->aspect);
    NdLaBarrier(dfn, command_buffer, h.destination->resource.image, h.destination->aspect,
                h.destination->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, sync.stages,
                sync.access, kNdLaDepthStages, kNdLaDepthAccess);
    h.destination->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  }
  // the descriptor written at H says SHADER_READ_ONLY for G's view (D2's rename, NdR3D2SampledView
  // put G there at H). A late P8 may come after G left that layout: at D2's copy-on-write point
  // (NdR3ChainPay leaves G in TRANSFER_SRC) or in the scope-begin hook of a scope attaching G
  // (TransitionRenderingTarget ran first: DEPTH_STENCIL_ATTACHMENT). G is put back for the draw and
  // returned to the layout its next user expects afterwards.
  NativeSurfaceImage* const g = h.g_surface;
  const VkImageLayout g_layout = NdR3D3GToSampled(dfn, command_buffer, g);
  dfn.vkCmdBeginRendering(command_buffer, &info);
  const VkViewport viewport{0.0f, 0.0f, float(h.width), float(h.height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {h.width, h.height}};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              resolve_conversion_pipeline_layout_, 0, 1, &h.set, 0, nullptr);
  dfn.vkCmdPushConstants(command_buffer, resolve_conversion_pipeline_layout_,
                         VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(h.float24), &h.float24);
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, "depth-handoff");
#endif
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  dfn.vkCmdEndRendering(command_buffer);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  if (g_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && g &&
      g->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    const NativeImageLayoutSynchronization back = ImageLayoutSynchronization(g_layout, g->aspect);
    NdLaBarrier(dfn, command_buffer, g->resource.image, g->aspect,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, g_layout, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT, back.stages, back.access);
    g->layout = g_layout;
  }
}

// ------------------------------------------------------------- per command / frame end ----
// Before `command` (the caller ended any open scope): copy-on-write payments, the D3 late
// flush / compare.
void Gta4NativeGraphicsSystem::NdR3ChainBeforeCommand(VkCommandBuffer command_buffer,
                                                     const NativeCommand* command) {
  NdR3ChainState& s = *nd_r3_chain_;
  const auto& dfn = s.device->functions();
  (void)dfn;
  // D2: the first writer of G.
  if (s.d2.in_window && s.d2.end == command) {
    s.d2.in_window = false;
    if (s.d2.sample && s.debt_b.g && s.debt_b.t) {
      NdR3ChainCompare(command_buffer, 0, s.debt_b.g->resource.image, s.debt_b.g->layout,
                       s.debt_b.t->resource.image, s.debt_b.t->layout,
                       VK_IMAGE_ASPECT_DEPTH_BIT | (s.debt_b.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u),
                       s.debt_b.g->width, s.debt_b.g->height, nullptr);
    }
    if (NdR3DebtOpen(kNdR3DebtB)) {
      NdR3PayDebts(command_buffer, 1u << kNdR3DebtB, kNdR3PayWriter);
      ++s.counters[0][kNdR3ChCow];
    }
  }
  // D4: the first writer / observer of I0 (r3c: wherever the swaps moved it): (d) then an open
  // (e) of this frame's I0 are paid (the conversion reads I0 before the deferred clear).
  if (s.d4.in_window && s.d4.end == command) {
    s.d4.in_window = false;
    // The negative control compares AFTER the window's end (a resolve: NdR3ChainAfterResolve).
    if (s.d4.sample && s.d4_neg) {
      if (command && command->type == CommandType::kResolve)
        s.d4_neg_after = command;
      else
        NdLog(fmt::format("nd-r3-oracle-skip item=d4 f={} reason=neg_end_not_resolve kind={}", s.plan_frame,
                          kNdR3TrackEndNames[s.d4_track.end_kind < kNdR3TrackEndKinds ? s.d4_track.end_kind : 0]));
    } else if (s.d4.sample) {
      NdR3D4Compare(command_buffer);
    }
    if (NdR3DebtOpen(kNdR3DebtD) || NdR3DebtOpen(kNdR3DebtE)) {
      NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayWriter);
      ++s.counters[2][kNdR3ChCow];
    }
  }
  // Debt (e) (r3c): the command after the expected discharge scope. Discharged there: the D4e
  // oracle reads I0 back (inside the debt's areas every texel must be V). Still open: paid now.
  if (s.e_next == command && command) {
    if (s.e_discharged && s.e_sample) {
      s.e_sample = false;
      NativeSurfaceImage* holder = nullptr;
      NativeTextureImage* holder_texture = nullptr;
      if (NdR3D4Holder(s.debt_e.image, &holder, &holder_texture) && holder &&
          s.debt_e.format == VK_FORMAT_R8G8B8A8_UNORM) {
        std::array<uint8_t, 4> want{};
        for (uint32_t k = 0; k < 4; ++k) {
          const float v = std::clamp(s.e_sample_value.float32[k], 0.0f, 1.0f);
          want[k] = uint8_t(std::lround(v * 255.0f));
        }
        const VkRect2D win[2] = {s.e_sample_treatment.left_area, s.e_sample_treatment.right_area};
        NdR3ChainCompare(command_buffer, 3, holder->resource.image, holder->layout, VK_NULL_HANDLE,
                         VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_ASPECT_COLOR_BIT, holder->width,
                         holder->height, win, want.data());
      } else {
        NdLog(fmt::format("nd-r3-oracle-skip item=d4e f={} reason=holder", s.plan_frame));
      }
    }
    if ((nd_r3_chain_frame_ & 8u) && NdR3DebtOpen(kNdR3DebtE) &&
        g_nd_r3_debts.since_frame[kNdR3DebtE] != s.plan_frame) {
      NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayObserver);
    }
    nd_r3_chain_frame_ &= uint8_t(~8u);
  }
  // D3: no scope attached the handoff's destination before the plan's horizon (r3d: `check` is
  // the horizon, no longer the end of P11's planned run): today's P8, late.
  // Or at a later command of the horizon rule / D2's copy-on-write point (NdR3ChainDue
  // stop_at: the planned horizon was skipped by the record loop) - counted as f_check + x_stop.
  const bool d3_stop = command && s.d3.stop_at == command;
  s.d3.stop_at = nullptr;
  if (s.d3.pending && (s.d3.check == command || d3_stop)) {
    ++s.counters[1][kNdR3ChFallback];
    ++s.d3_fallback[kNdR3D3FbCheck];
    if (s.d3.check != command) ++s.d3x[kNdR3D3xStop];
    s.d3.opener = command;
    s.d3.decision = kNdR3D3FbCheck;
    NdR3D3Flush(command_buffer);
  }
  // r3d: the oracle compare at the horizon, or before a later draw of d810's image that may write
  // depth-stencil (NdR3ChainDue d3_compare_before), when no scope begin came first.
  if (s.d3.compare_due &&
      (s.d3.check == command || d3_stop ||
       (s.d3.folded && command && command->pipeline_state && s.d3.dst_handle &&
        command->pipeline_state->depth_stencil.handle == s.d3.dst_handle))) {
    s.d3.compare_due = false;
    if (s.d3.folded && s.d3.destination && s.d3_scratch.image) {
      NdR3ChainCompare(command_buffer, 1, s.d3.destination->resource.image, s.d3.destination->layout,
                       s.d3_scratch.image, s.d3_scratch.layout,
                       VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, s.d3.width,
                       s.d3.height, nullptr);
    }
  }
}

// After the record loop, outside any scope.
void Gta4NativeGraphicsSystem::NdR3ChainEndFrame(VkCommandBuffer command_buffer) {
  nd_r3_chain_recording_ = false;
  if (!nd_r3_chain_) return;
  NdR3ChainState& s = *nd_r3_chain_;
  if (nd_r3_chain_frame_) {
    if (s.d3.pending) {
      ++s.counters[1][kNdR3ChFallback];
      ++s.d3_fallback[kNdR3D3FbFrameEnd];
      s.d3.decision = kNdR3D3FbFrameEnd;
      NdR3D3Flush(command_buffer);
    }
    // r3d: a folded frame whose compare point did not come (no later scope / writer / horizon).
    if (s.d3.compare_due && s.d3.folded && s.d3.destination && s.d3_scratch.image)
      NdR3ChainCompare(command_buffer, 1, s.d3.destination->resource.image, s.d3.destination->layout,
                       s.d3_scratch.image, s.d3_scratch.layout,
                       VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, s.d3.width,
                       s.d3.height, nullptr);
    s.d3.compare_due = false;
    // r3d D3 diagnostics: per-frame counters and, on log frames, where the decision was taken
    // and what the record loop did with each window command (flags: 1 reached NdR3ChainDue,
    // 2 began a scope, 4 that scope attached the handoff's destination, 8 handoff pending then).
    if (s.d3.planned) {
      if (s.d3.p11_seen) ++s.d3x[kNdR3D3xP11Seen];
      if (s.d3.p11_hook) ++s.d3x[kNdR3D3xP11Hook];
      if (s.d3.run_end_pending) ++s.d3x[kNdR3D3xRunEnd];
      if (s.d3.log || s.d3.decision != s.d3_log_decision) {
        if (s.d3_logs < 64) {
          ++s.d3_logs;
          size_t opener = SIZE_MAX;
          std::string flags;
          for (size_t k = 0; k < s.d3_window.size(); ++k) {
            if (s.d3_window[k] == s.d3.opener) opener = s.d3.h_index + k;
            flags += fmt::format(" {}:{}", s.d3.h_index + k, uint32_t(s.d3_window_flags[k]));
          }
          const uint32_t d = s.d3.decision;
          NdLog(fmt::format(
              "nd-r3/chain: d3 rec f={} decision={} opener={}{} p11={} p11_seen={} p11_hook={} "
              "run_end={} run_end_pending={} horizon={} hooks_pending={} flags:{}",
              s.plan_frame,
              d == kNdR3D3Folded ? std::string("fold")
                                 : d < kNdR3D3FbCount ? std::string("f_") + kNdR3D3FbNames[d]
                                                      : std::string("-"),
              opener != SIZE_MAX ? std::to_string(opener) : std::string(s.d3.opener ? "?" : "-"),
              s.d3.opener == s.d3.p11 ? "(p11)" : "", s.d3.p11_index, s.d3.p11_seen ? 1 : 0,
              s.d3.p11_hook ? 1 : 0,
              s.d3.run_end_index != SIZE_MAX ? std::to_string(s.d3.run_end_index) : std::string("-"),
              s.d3.run_end_pending ? 1 : 0,
              s.d3.horizon_index != SIZE_MAX ? std::to_string(s.d3.horizon_index) : std::string("-"),
              s.d3.hooks_pending, s.d3.log ? flags : std::string(" (not a log frame)")));
        }
        s.d3_log_decision = s.d3.decision;
      }
    }
    // A rename that reached the frame end: its debt crosses the frame, unless the next frame is
    // predicted to clamp eye scopes differently (D4: its payment replays an eye scope).
    if (s.d2.in_window) {
      s.d2.in_window = false;
      ++s.counters[0][kNdR3ChFrameEnd];
      if (s.d2.sample && s.debt_b.g && s.debt_b.t)
        NdR3ChainCompare(command_buffer, 0, s.debt_b.g->resource.image, s.debt_b.g->layout,
                         s.debt_b.t->resource.image, s.debt_b.t->layout,
                         VK_IMAGE_ASPECT_DEPTH_BIT | (s.debt_b.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u),
                         s.debt_b.g->width, s.debt_b.g->height, nullptr);
    }
    if (s.d4.in_window) {
      s.d4.in_window = false;
      ++s.counters[2][kNdR3ChFrameEnd];
      if (s.d4.sample && s.d4_neg)  // No writer of I0 in this frame - the control cannot run
        NdLog(fmt::format("nd-r3-oracle-skip item=d4 f={} reason=neg_frame_end", s.plan_frame));
      else if (s.d4.sample)
        NdR3D4Compare(command_buffer);
      // The debts cross the frame (807 = I0 with its deferred clear) unless the next frame cannot
      // settle them exactly: a whole-eye frame (a later windowed conversion / clear would leave
      // 807 / I0 outside the window as the whole-eye ones did not) or a predicted window change.
      if ((NdR3DebtOpen(kNdR3DebtD) || NdR3DebtOpen(kNdR3DebtE)) &&
          (s.d4.whole || !quest_stereo::NdNextFrameWindowSame()))
        NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayFrameEnd);
    }
    if (s.d4_neg_after) {  // The control's resolve did not reach NdR3ChainAfterResolve
      s.d4_neg_after = nullptr;
      NdLog(fmt::format("nd-r3-oracle-skip item=d4 f={} reason=neg_not_recorded", s.plan_frame));
    }
    // an (e) opened this frame outside that path (P7 deferred while D4's resolve did not reach its
    // hook: in_window false - a broken frame) still must not cross into a frame that cannot
    // discharge it exactly: the same whole-eye / window-change rule, from P7's treatment.
    if (NdR3DebtOpen(kNdR3DebtE) && g_nd_r3_debts.since_frame[kNdR3DebtE] == s.plan_frame) {
      const NdR3ChainState::DebtE& e = s.debt_e;
      const bool e_whole = e.treatment.kind != 1 ||
                           (e.treatment.left_area.extent.width >= e.width &&
                            e.treatment.left_area.extent.height >= e.height &&
                            e.treatment.right_area.extent.width >= e.width &&
                            e.treatment.right_area.extent.height >= e.height);
      if (e_whole || !quest_stereo::NdNextFrameWindowSame())
        NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayFrameEnd);
    }
    // One-shot diagnostic of D4's window (first planned frames, then on a change).
    if (s.d4.planned) {
      // (B1 D2-3, gta4_quest_nd_hooks 8: keyed by the shape - e / end relative to r - and rate-limited
      // after 4 lines, as the d2 line.)
      NdR3ChainState::WindowLog& w = s.d4_log;
      const NdR3ImageTrack& t = s.d4_track;
      const bool shape_key = (nd_hooks_ & kNdHookLog) != 0;
      const auto rel = [&](size_t x) {
        return x != SIZE_MAX && s.d4_r_index != SIZE_MAX && x >= s.d4_r_index ? x - s.d4_r_index : x;
      };
      const bool changed =
          shape_key ? (w.end != rel(t.end) || w.e != rel(t.e) || w.kind != t.end_kind)
                    : (w.start != s.d4_r_index || w.end != t.end || w.e != t.e || w.kind != t.end_kind);
      ++w.since;
      if (w.count < 4 || changed) {
        if (shape_key && w.count >= 4 && w.since < kNdR3WindowLogEvery) {
          ++w.suppressed;
        } else {
          ++w.count;
          w.start = shape_key ? 0 : s.d4_r_index;
          w.end = shape_key ? rel(t.end) : t.end;
          w.e = shape_key ? rel(t.e) : t.e;
          w.kind = t.end_kind;
          NdLog(fmt::format("nd-r3/chain: d4 plan f={} r={} e={} end={} kind={} whole={}{}", s.plan_frame,
                            s.d4_r_index,
                            t.e != SIZE_MAX ? std::to_string(t.e) : std::string("-"),
                            t.end != SIZE_MAX ? std::to_string(t.end) : std::string("-"),
                            kNdR3TrackEndNames[t.end_kind < kNdR3TrackEndKinds ? t.end_kind : 0],
                            s.d4.whole ? 1 : 0,
                            shape_key ? fmt::format(" suppressed={}", w.suppressed) : std::string()));
          w.since = 0;
          w.suppressed = 0;
        }
      }
    }
  }
  // Debt (e) owed from an EARLIER frame that this frame did not settle (no discharge scope, no
  // e_next): paid now, with (d) before it.
  if (NdR3DebtOpen(kNdR3DebtE) && g_nd_r3_debts.since_frame[kNdR3DebtE] != s.plan_frame)
    NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayFrameEnd);
  nd_r3_chain_frame_ = 0;
  // Counters.
  if (s.report_frames >= 150 || (s.report_frames && !s.chain)) {
    const double n = double(s.report_frames ? s.report_frames : 1);
    std::string items;
    for (uint32_t item = 0; item < kNdR3ChItems; ++item) {
      items += fmt::format(" {}=", kNdR3ChItemNames[item]);
      if (item == 3) {  // D4e: oracle samples only
        items += fmt::format("sampled:{:.2f}", s.counters[item][kNdR3ChSampled] / n);
        continue;
      }
      for (uint32_t k = 0; k < kNdR3ChSlots; ++k)
        items += fmt::format("{}{}:{:.2f}", k ? "," : "", kNdR3ChNames[k], s.counters[item][k] / n);
      for (uint32_t k = 1; k < kNdR3RefCount; ++k)
        if (s.refused[item][k]) items += fmt::format(",r_{}:{}", kNdR3RefNames[k], s.refused[item][k]);
      if (item == 1) {
        for (uint32_t k = 0; k < kNdR3D3FbCount; ++k)
          if (s.d3_fallback[k]) items += fmt::format(",f_{}:{}", kNdR3D3FbNames[k], s.d3_fallback[k]);
        for (uint32_t k = 0; k < kNdR3D3xCount; ++k)  // r3d
          items += fmt::format(",x_{}:{:.2f}", kNdR3D3xNames[k], s.d3x[k] / n);
      }
      if (item == 2)
        for (uint32_t k = 0; k < kNdR3D4xCount; ++k)
          items += fmt::format(",{}:{:.2f}", kNdR3D4xNames[k], s.d4x[k] / n);
    }
    std::string debts;
    for (const uint32_t d : {uint32_t(kNdR3DebtB), uint32_t(kNdR3DebtD), uint32_t(kNdR3DebtE)}) {
      const NdR3Debts& g = g_nd_r3_debts;
      debts += fmt::format(" {}=paid:{}/{}/{}/{}/{},superseded:{},lost:{}", kNdR3DebtNames[d],
                           g.paid[d][0], g.paid[d][1], g.paid[d][2], g.paid[d][3], g.paid[d][4],
                           g.superseded[d], g.lost[d]);
    }
    // (r3c: chain = the whole latched cvar, D1 included; items = its D2 | D3 | D4 bits.)
    NdLog(fmt::format("nd-r3/chain: n={} chain=0x{:X} items=0x{:X} oracle={}{} debts=open:0x{:X}{}",
                      s.report_frames, s.chain_cvar, s.chain, s.oracle, items, g_nd_r3_debts.open,
                      debts));
    for (auto& c : s.counters) std::fill(std::begin(c), std::end(c), 0);
    for (auto& r : s.refused) std::fill(std::begin(r), std::end(r), 0);
    s.d4x = {};
    s.d3_fallback = {};
    s.d3x = {};
    s.report_frames = 0;
  }
}

// ------------------------------------------------------------------ D4 / debt (e) (r3c) ----
// D4's micro-oracle compare: I0 (in its holder now) against 807, inside the conversion's areas.
// S9: `neg` = the negative control (after P7's clear of I0): logged verdict CONTROL_OK / CONTROL_MISSED.
void Gta4NativeGraphicsSystem::NdR3D4Compare(VkCommandBuffer command_buffer, bool neg) {
  NdR3ChainState& s = *nd_r3_chain_;
  NativeSurfaceImage* holder = nullptr;
  NativeTextureImage* holder_texture = nullptr;
  if (!s.debt_d.t || !NdR3D4Holder(s.d4.image, &holder, &holder_texture)) {
    NdLog(fmt::format("nd-r3-oracle-skip item=d4 f={} reason=holder{}", s.plan_frame, neg ? " neg=1" : ""));
    return;
  }
  const VkImageLayout layout = holder ? holder->layout : holder_texture->layout;
  const VkRect2D win[2] = {s.debt_d.treatment.left_area, s.debt_d.treatment.right_area};
  NdR3ChainCompare(command_buffer, 2, s.d4.image, layout, s.debt_d.t->resource.image,
                   s.debt_d.t->layout, VK_IMAGE_ASPECT_COLOR_BIT, s.debt_d.t->width,
                   s.debt_d.t->height, win);
  if (neg && s.cmp.pending && s.cmp.item == 2 && s.cmp.frame == s.plan_frame) s.cmp.neg = true;
}

// RecordResolveClears, colour clear of `surface` about to be recorded (before its barrier): is
// it P7's clear of I0, deferred (debt (e))? True: the caller records neither the barrier nor the
// scope (claims, C2 record and the rest of the bookkeeping run as before).
bool Gta4NativeGraphicsSystem::NdR3D4DeferClear(VkCommandBuffer command_buffer,
                                                const NativeCommand& command,
                                                NativeSurfaceImage& surface,
                                                const uint32_t clear_color_bits[4],
                                                bool full_rectangle, bool explicit_clear) {
  NdR3ChainState& s = *nd_r3_chain_;
  if (!s.d4.planned || !s.d4_e_cmd || &command != s.d4_e_cmd) return false;
  // The draws after P7 were prepared against I0's view (the walk kept the rename past P7): a
  // refusal here leaves them reading the cleared I0 - a broken frame (counted, logged).
  const auto broken = [&](const char* why) {
    ++s.d4x[kNdR3D4xEBroken];
    ++s.counters[2][kNdR3ChBroken];
    NdLog(fmt::format("nd-r3/chain: d4 broken f={} (P7's clear not deferred: {})", s.plan_frame, why));
    return false;
  };
  if (surface.resource.image != s.d4.image || !surface.resource.view) return broken("image");
  if (!full_rectangle || explicit_clear) return broken("partial / explicit clear");
  // the materialization before the clear was skipped only with both cvars (hot reload
  // since the plan): otherwise PrepareSurfaceContent may already have written I0.
  if (!REXCVAR_GET(gta4_native_clear_skips_materialization) ||
      !REXCVAR_GET(gta4_native_lossless_resolve_optimization))
    return broken("materialization");
  if (surface.aspect != VK_IMAGE_ASPECT_COLOR_BIT || surface.samples != VK_SAMPLE_COUNT_1_BIT ||
      surface.is_reflection)
    return broken("shape");
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = surface.resource.view;
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea.extent = {surface.width, surface.height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &attachment;
  const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
  if (t.dead_skip || t.multiview) return broken("treatment");
  // An older (e) not settled yet (another image): paid first, before this one opens.
  if (NdR3DebtOpen(kNdR3DebtE)) NdR3PayDebts(command_buffer, 1u << kNdR3DebtE, kNdR3PayWriter);
  NdR3ChainState::DebtE& e = s.debt_e;
  e = NdR3ChainState::DebtE{};
  e.surface = &surface;
  e.image = surface.resource.image;
  e.view = surface.resource.view;
  e.format = surface.format;
  e.width = surface.width;
  e.height = surface.height;
  for (uint32_t k = 0; k < 4; ++k) e.value.float32[k] = std::bit_cast<float>(clear_color_bits[k]);
  e.treatment = t;
  e.key = NdR3ChainAccess::Key(surface.descriptor);
  e.frame = s.plan_frame;
  NdR3DebtSet(kNdR3DebtE, &NdR3ChainPayThunk, this, s.plan_frame);
  ++s.d4x[kNdR3D4xEDeferred];
  return true;
}

// Main loop, right before a scope begins (or is deferred by T4), after NdR3DebtScope: a scope
// attaching the surface that holds I0 (or an alias of its memory) settles an open debt (e).
// Returns the colour attachments whose LOAD became CLEAR V (no implicit-clear claim: T4's
// convention, quest_no_claim_colors).
uint32_t Gta4NativeGraphicsSystem::NdR3DebtEScope(VkCommandBuffer command_buffer,
                                                  NativeRenderingTarget& target,
                                                  const VkRenderingInfo& info,
                                                  VkRenderingAttachmentInfo* colors) {
  if (!nd_r3_chain_ || !NdR3DebtOpen(kNdR3DebtE)) return 0;
  NdR3ChainState& s = *nd_r3_chain_;
  NdR3ChainState::DebtE& e = s.debt_e;
  int32_t slot = -1;
  bool alias = false;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
    NativeSurfaceImage* c = (target.color_attachment_mask & (1u << i)) ? target.color_surfaces[i] : nullptr;
    if (!c) continue;
    if (c == e.surface && c->resource.image == e.image) slot = int32_t(i);
    else if (c == e.surface || c->resource.image == e.image ||
             NdR3ChainAccess::Key(c->descriptor).Same(e.key))
      alias = true;
  }
  if (target.depth_stencil_attachment_active && target.depth_surface &&
      (target.depth_surface == e.surface ||
       NdR3ChainAccess::Key(target.depth_surface->descriptor).Same(e.key)))
    alias = true;
  if (slot < 0 && !alias) return 0;
  // THIS frame's (e) touched by a scope inside D4's window (the plan's track did not end the
  // window here: a plan / recorder mismatch). Settling it (either way) clears I0 while the draws
  // prepared after this point still sample I0 as 807: a broken frame, counted.
  if (g_nd_r3_debts.since_frame[kNdR3DebtE] == s.plan_frame && s.d4.in_window) {
    ++s.d4x[kNdR3D4xEBroken];
    ++s.counters[2][kNdR3ChBroken];
    NdLog(fmt::format("nd-r3/chain: d4 broken f={} (debt e touched by a scope inside the window: "
                      "slot={} alias={})", s.plan_frame, slot, alias ? 1 : 0));
  }
  if (slot >= 0 && !alias && colors && uint32_t(slot) < info.colorAttachmentCount &&
      colors[slot].imageView == e.surface->resource.view &&
      colors[slot].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) {
    // Equal eye areas (not coverage, as debt (a)): a LOAD turned CLEAR writes V over the whole
    // render area, where the old path loads V only inside P7's areas.
    const quest_stereo::ScopeTreatment now = quest_stereo::GetScopeTreatment(command_buffer, info);
    if (!now.dead_skip && !now.multiview && quest_stereo::SameScopeTreatment(e.treatment, now)) {
      colors[slot].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      colors[slot].clearValue.color = e.value;
      NdR3DebtSupersede(kNdR3DebtE);
      if (NdR3DebtOpen(kNdR3DebtD)) {
        // (d) cannot be replayed from I0 any more (expected: superseded by this frame's R).
        s.debt_d.source_cleared = true;
      }
      ++s.d4x[kNdR3D4xEDischarged];
      s.e_discharged = true;
      s.e_sample_treatment = now;
      s.e_sample_value = e.value;
      // the D4e readback at e_next sees I0 after e_first's whole scope (the scope is ended right
      // before e_next): it must be e_first's own scope (NdR3ChainDue's command), and e_first
      // must not draw into the slot. P-2 is a 0-draw kClear (flow 699): if it clears this slot
      // itself (vkCmdClearAttachments, full surface), both paths end with ITS value there
      // (checked against it); a partial clear or a draw: no sample (reason first_writes).
      if (s.e_sample) {
        const NativeCommand* first = s.e_first;
        bool valid = first && s.e_cur == first && first->type == CommandType::kClear &&
                     first->bytes.size() >= sizeof(ClearCommand);
        if (valid) {
          ClearCommand clear{};
          std::memcpy(&clear, first->bytes.data(), sizeof(clear));
          if (clear.flags & (1u << uint32_t(slot))) {
            valid = clear.left <= 0 && clear.top <= 0 &&
                    clear.right >= int32_t(target.logical_width) &&
                    clear.bottom >= int32_t(target.logical_height);
            for (uint32_t k = 0; k < 4; ++k)
              s.e_sample_value.float32[k] = std::bit_cast<float>(clear.color_bits[k]);
          }
        }
        if (!valid) {
          s.e_sample = false;
          NdLog(fmt::format("nd-r3-oracle-skip item=d4e f={} reason=first_writes", s.plan_frame));
        }
      }
      if (!s.e_sample) nd_r3_chain_frame_ &= uint8_t(~8u);  // no e_next work left
      return 1u << uint32_t(slot);
    }
  }
  // Any other scope touching it: pay (d) then (e) first (outside any scope here) and bring the
  // attachments back to their layouts.
  if (NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayObserver))
    TransitionRenderingTarget(command_buffer, target);
  nd_r3_chain_frame_ &= uint8_t(~8u);
  return 0;
}

// A resolve reads `object` (NdR3DebtTouch): the surface holding I0 owes (e): pay (d), (e) first.
void Gta4NativeGraphicsSystem::NdR3DebtETouch(VkCommandBuffer command_buffer, const void* object) {
  if (!nd_r3_chain_ || !NdR3DebtOpen(kNdR3DebtE) || !object) return;
  NdR3ChainState& s = *nd_r3_chain_;
  const NativeSurfaceImage* surface = static_cast<const NativeSurfaceImage*>(object);
  if (surface != s.debt_e.surface && surface->resource.image != s.debt_e.image &&
      !NdR3ChainAccess::Key(surface->descriptor).Same(s.debt_e.key))
    return;
  NdR3PayDebts(command_buffer, (1u << kNdR3DebtD) | (1u << kNdR3DebtE), kNdR3PayObserver);
  nd_r3_chain_frame_ &= uint8_t(~8u);
}

// A destroyed surface takes (e)'s content with it (both paths lose it).
void Gta4NativeGraphicsSystem::NdR3DebtEForget(const void* object) {
  if (!nd_r3_chain_ || !NdR3DebtOpen(kNdR3DebtE) || object != nd_r3_chain_->debt_e.surface) return;
  NdR3DebtSupersede(kNdR3DebtE);
  nd_r3_chain_->debt_e.surface = nullptr;
}

void Gta4NativeGraphicsSystem::NdR3ChainRelease() {
  if (!nd_r3_chain_) return;
  NdR3ChainState& s = *nd_r3_chain_;
  // Debts cannot be paid without a frame: their images go away with the device.
  g_nd_r3_debts.open &= ~((1u << kNdR3DebtB) | (1u << kNdR3DebtD) | (1u << kNdR3DebtE));
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice d = s.device->device();
    for (auto& r : s.retired_views) dfn.vkDestroyImageView(d, r.second, nullptr);
    for (VkImageView v : {s.gviews.depth, s.gviews.stencil})
      if (v) dfn.vkDestroyImageView(d, v, nullptr);
    for (auto& p : s.d3_pipelines)
      if (p.pipeline) dfn.vkDestroyPipeline(d, p.pipeline, nullptr);
    nd_dr::DestroyImage(s.device, s.d3_scratch);
    NdR3ChainState::Compare& c = s.cmp;
    if (c.mapping) dfn.vkUnmapMemory(d, c.memory);
    if (c.buffer) dfn.vkDestroyBuffer(d, c.buffer, nullptr);
    if (c.memory) dfn.vkFreeMemory(d, c.memory, nullptr);
  }
  nd_r3_chain_.reset();
  nd_r3_chain_frame_ = 0;
  nd_r3_chain_walk_ = false;
}
