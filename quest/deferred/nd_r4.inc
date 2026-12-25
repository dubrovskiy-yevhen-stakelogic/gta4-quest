// R4.X probes.
// Part of quest/deferred, included by graphics_system.cpp after nd_r3_chain.inc (member
// definitions of Gta4NativeGraphicsSystem inside rex::graphics::gta4_native). Reused as they are:
// nd_dual_record.inc (nd_dr:: scratch images, ConsumeTexel, Seed, NdDrSuspendHooks), nd_la.inc
// (NdLaBarrier, NdLaAlign, the access masks), nd_r3_plan.inc (NdR3StateOf, NdR3VkRect, the D1
// plan / debt (a) of R3), nd_r3_common.h (latch g_nd_r3, debts). The pure decisions:
// nd_r4_plan_logic.h (host test tests/nd_r4_plan_tests.cpp).
//
// gta4_quest_nd_ps41 (bit mask, hot reload, latched per prepared frame, default 0 = today's path,
// every hook one byte / pointer test):
//   0x1   R4: ps41 is not drawn at P5; P9 (the materialization of 813 into S12 before ps31) is
//         not recorded (bookkeeping only); P7 (the colour clear of I526 at resolve 274) is
//         deferred to the start of resolve 812 (P12); ps41 is drawn by the stock pipeline into
//         its own scope F1 = [-, -, c812] + Zr right after ps31 (P10), Zr an eye-size scratch
//         D32S8 (load / store DONT_CARE: depth off, stencil ALWAYS / KEEP - the D1a predicate).
//   0x10 P4 (the depth clear of d529 before ps41) as R3 debt (a): R3's NdR3D1Defer with its foveation refusal
//         lifted (nd_r4_owns_p4_). Needs gta4_quest_nd_chain & 1 (the D1 plan and latch of R3); without it
//         counted p4_no_d1 and the core runs without it.
//   0x100 dry-run and probes R4.X (X1, X3, X5, X11 as logs; X4 = O2, X6, X10 as readbacks of
//         the oracle below) on every planned frame, whatever 0x1 says. Without 0x1 the frame is
//         today's path (old-path frames: R4 records nothing but the probes).
//   0x2   R4 (with 0x1): ps41' - the stock pixel module with its colour outputs relocated
//         (nd_spirv_reloc.h: out2 -> Location 0, out0 -> 2, out1 -> 1, proven to differ in nothing
//         else) - is drawn as the first colour draw of P11 (`[c812] + d810`), right after R3 D3's
//         handoff draw (or at P11's begin when D3 is off); F1 is the exact fallback (below).
//   0x4   R4 (with 0x1): the images C (S2's at the
//         frame start) and S (S12's) are renamed for the frame's first part - E1 at the first command
//         attaching S2 exchanges the two surface objects' images, so the G-buffer writes RT2 straight
//         into S; E2 at ps31 exchanges S12's and T's images back into the old path's roles and ps31
//         (P10, the copy T -> S12) is not recorded (its bookkeeping is: P9 through NdR4Mat812, the
//         kDrawColor claim, its sampled views). Gates: the plan's scans; the previous frame's P7 / P12
//         cleared exactly these images with the same value (V7 == V12) over eye areas that contain this
//         frame's (window unchanged / shrunk, whole-eye after whole-eye); not with the dry-run bit. A frame
//         stopping between E1 and E2 restores the roles at its exit (E2 when 274 has executed, else E1
//         undone). Oracle item g0: C and S compared over this frame's eye area right before E1 (alt 4: right
//         after the G-buffer - differences required, a sensitivity control only; alt 5: C at E1 against C
//         after the G-buffer - 0 required, the positive control that RT2 went into S). Record-time: every
//         scope attaching S in [E1, E2) gets E1's eye treatment (else counted scope_mismatch / lost); the
//         previous frame's tail after 812 must not write S2 / S12 (planner, reason "tail"). fix: before ps41
//         the plan refuses only S12's HANDLE (other surfaces of S12's EDRAM base word would refuse every
//         frame, "s12_early"); the alias path is the owner gate (latch / E1 "s12_owner": S12's object owns no
//         placement key). nd-r4/rename: first=[the window's first refusing command] s12_other=[commands
//         reaching S12 through another handle, not refused].
//   0x20 (with 0x1; not bit-exact by construction): on a frame that took R4's skip at ps41 ps41 is NOT
//         recorded at all (no F1 / F0 / fold later) and the composites sampling T (812 after its swap) get
//         mode 4 (split_postfx_applied 4 = gta4_quest_composite_filter 0's centre texel, nd_r4_plan_logic.h
//         "0x20" proves it covers every reader of 812.a). Kept from R4's skip: P5's colour claim, the
//         consumption of d529's LOAD, P7 deferred to P12 (the R4 history needs the P12 payment), P9 dropped
//         (NdR4Mat812), P4 as debt (a). Added: the note of ps41's sampled views (F1 /
//         F0 used to make it). Gates (refusal = the frame runs R4 with F1 as before, counted
//         nops41_gate=<reason>): the plan's reader scan NdR4NoPs41Readers (after 812: only lights and 7756 /
//         5D2A sample T, no resolve into / handoff from T; before 768 only lights - every planned frame when
//         the R4 scans built those commands, else every 16th, sticky: a one-frame-late heuristic, the
//         record-time watch below is the check), the R4 skip itself, gta4_quest_composite_filter < 2, modern
//         shaders off (F6: the split postfx's apply_stipple_filter reads T.a whatever the filter; it needs
//         modern shaders, so this is also the split gate - split_postfx_applied is not known at ps41), no
//         temporal mode on a planned composite reader, the oracle item is not o1; 0x20 without 0x1 is counted
//         `off`, a live frame that never reaches ps41 `no_ps41`. Record (the watch, byte test nd_r4_comp4_):
//         from 812 (NdR4AtResolve; not from ps41 - ps31 reads T in (274, 812)) to the frame's end, and in the
//         next frame up to its first resolve into T / its 768 (the prefix: T still holds this 812):
//         BuildSharedConstantKey -> NdR4CompositeKey forces mode 4 on 7756 / 5D2A sampling T; any other
//         non-light draw sampling T then is counted comp_miss (prefix_miss in the prefix; logged). R113 R8's
//         memo key gets 0x200 in its composite word for the forced draws. Counters (own line nd-r4/nops41):
//         nops41=live:..,comp4:..,comp_miss:..,prefix_miss:..,comp_other:..,
//         prefix_frames:..,no812:..,prefix_scans:.. nops41_gate=<reason>:.. first=[..].
//   0x8 / 0x40 (R4, options): not in this build, counted "unimpl"; the frame runs R4
//          when 0x1 is set.
//   R3 D2 at VRS >= 2x2: with 0x1 | 0x10 and gta4_quest_nd_chain & 1 the prepare-time D2 plan
//         (nd_r3_chain.inc) trusts D1's dropped writes of G when NdR4PredictsP4() - the last 4 recorded
//         frames owned P4 and wrote ps41 through R4: ps41 never attaches G and P4 is debt (a), so D2's window
//         reaches the frame end and the copy 529 -> 805 disappears at VRS 4 as at VRS 0.
//         the trust is the cvars alone (NdR4WantsP4) and the window that passes D1's drops OWNS them at
//         record (g_nd_r3_plan.d2_through_frame): P4 deferred, ps41 "transparent" where R4 does not skip it
//         (nd_r3_plan.inc) - an R4 miss (latch, ps41 refusal, R3 old-path frame) stays exact. Counters
//         nd-r3/d2v4; fault injection gta4_quest_nd_r4_force_miss / _mode (forced= in nd-r4/p4).
//
// ---- R4 FOLD ------------------------------------------------------------
// At the first command after ps31 (NdR4BeforeCommand) a fold frame does not record F1 but waits
// for the next scope begin (fold_wait). NdR4AtScopeBegin (draw path, after R3's
// NdR3D3AtScopeBegin, before vkCmdBeginRendering, outside any scope) accepts the fold when: the
// scope is plain (no probe / diagnostic / clear scope) and is P11 (only c812 = S12 at slot 0, a
// depth-stencil with both aspects); c812 begins with LOAD, no resolve (a load-op CLEAR / DONT_CARE writes
// before ps41'; a materialization into S12 while waiting takes F1 before it, NdR4Mat812); the slot-0 write
// mask is exactly A; its shape is P5's (extent, logical extent, samples, colour format of P5's slot 2, depth
// format, no reflection / presenter / temporal attachments, the same temporal_jitter; guest_samples may
// differ - P5 = the G-buffer's guest-2x view, P11 guest 1x, fold_fb=shape:150 - when ps41's effective
// pipeline sample mask is the same under both (guest, host) pairs: nd_r4_plan_logic.h NdR4FoldShape,
// sub-reasons fold_shape=, accepted guest mismatches fold_guest_ne, the first 2 refusals logged "nd-r4: fold
// shape");
// GetScopeTreatment of P11 equals P5's (SameScopeTreatment, the same `foveated`, an eye scope,
// not dead, not multiview); A and I526 are SHADER_READ_ONLY and I526 is
// the image of the open P7 deferral; C1a variants are not live (nd_geom_live_: the stock module
// of P5 would be another); the shared constant block of the draw in P11 (with NdR4SharedKey) is
// memcmp-equal to the block built for P5's target at the skip (shared_ne). Any miss: F1 right
// there (before P11 begins; ps41 first as in R4). Accepted: NdR4Ps41Draw right after vkCmdBeginRendering
// (after NdR3D3Draw) re-records the planned ps41 command into P11's own target with nd_r4_cmd_ set:
// GetOrCreateDrawPipeline -> NdR4Ps41Pipeline (ps41's fixed state with slot 2's blend control at slot 0;
// P11's target with P5's slot-2 write-mask nibble at slot 0; GetOrCreatePipeline with key.nd_light_variant =
// kNdR4VariantReloc, so the module block picks NdR4RelocModule of exactly the module index P5's key selects:
// pixel_module_variant, early tests; colourless is impossible with a colour attachment), BindCommonDrawState
// -> BuildSharedConstantKey -> NdR4SharedKey (color_output_mask / info = P5's), under NdDrSuspendHooks (the
// restore resets native_draw_state_cache_ and ubo_bound_layout_ so ps27 does not inherit ps41's bindings). A
// failed re-record inside P11 leaves ps41 for F1 at 812 (f1_late): exact too, because the planner proves the
// P11 draws (ps27 / ps28) neither write .a nor read destination alpha. O1 of a fold frame reads S12 and C' at
// 812 and compares .a only (P11 changed .rgb; ps41' writes only .a: the write mask).
//
// ORACLE EYE (R4.X run, fixed here): the eye used to alternate on the GLOBAL sample count while the items
// rotate with period 2 (dry: o2, x6) or 4 (live: o1, o2, o3, o5), so every item was pinned to one eye (o2
// always L, x6 always R) and O3's sentinel (samples & 2) was always 0xFFFFFFFF. Now every item has its own
// counter k: eye = k & 1, O3 sentinel = (k >> 1) & 1 (all four eye x sentinel combinations), counted at Begin
// so a skipped right eye cannot starve the left one.
//
// ---- PLAN (PrepareFrameTextures) ---------------------------------------------------------------
// NdR4PlanPrepare after NdR3ChainPlanFrame (before the walk): nd_r4_plan_logic.h NdR4PlanFrame
// over the walk's commands (guest keys, texture generations, the recorder's attachment rule).
// NdR4PlanCommit after the walk: the three swaps of 768 / 274 / 812 planned (command.resolve_swap),
// ps31's effective sampler point / point / point without aniso on T with one mip, c208.zw of ps31
// = 1/W, 1/H bit for bit (when the materialized constants are not available: counted c208_na and
// admitted - O2 is the check), D4 (R3 chain bit 8) not planned and debts (d) / (e) closed.
//
// ---- RECORD (RecordNativeFrame) ----------------------------------------------------------------
// NdR4FrameStart after NdR3ChainFrameStart: pays a P7 clear carried from an aborted frame; the
// frame is LIVE when 0x1, the plan of this frame committed ok, not an old-path frame (R3's
// g_nd_r3.old_path: diagnostic / probe / O-V / R2 / O-G / O-M1 frames; plus census and stats
// frames). nd_r4_frame_ = 1 live | 2 dry.
// NdR4AtDraw (main loop, before R3's NdR3D1Ps41, scope not split yet): at ps41 of a live frame
// the draw is skipped (the caller `continue`s) when no scope is open, the target is the planned
// shape (only c528 at RT2, 1440x1488 RGBA8), c528 / d529 hold current placement content (the old
// path materializes nothing here), A and T are SHADER_READ_ONLY, Zr exists and the P5 scope's
// stereo treatment is an eye scope, not dead, not multiview. The bookkeeping of the old draw is
// repeated: kDrawColor claims of the written colour slots, the consumption of d529's LOAD
// (NoteSampledViews(depth_view), as D1a); the sampled views are noted by the re-recorded draw.
// Remembered: the target (P5 snapshot), A's and T's VkImage (T holds I526 after the swap of 768).
// A refusal there leaves the frame on today's path (R3 then sees ps41 as usual: an R4-owned P4
// debt is paid before the P5 scope, NdR3DebtScope).
// NdR4AtResolveClear (RecordResolveClears, colour clear of 274, before its barrier): when the
// surface's image is the I526 ps41 sampled and the clear is a whole-surface load-op clear, the
// barrier and the scope are not recorded (I526 stays SHADER_READ_ONLY); the claims and C2 / C3
// notes run as before; the clear (view, value, extent, stereo treatment) goes to the P7 ledger.
// Otherwise F0: ps41 drawn right there into C (held by T after the swap, SHADER_READ_ONLY ->
// COLOR_ATTACHMENT -> back) with Zr, before I526 is cleared - then P7 records as usual.
// NdR4Due / NdR4BeforeCommand (top of each command, scope ended by the caller): F1 at the first
// command after ps31 (O2 / O3 samples before it, O1's readback after it); X6 / X10 / O2 of dry
// frames.
// NdR4Mat812 (RecordSurfaceMaterialization): the materialization into S12 while ps31 is the
// current command of a live frame records nothing but its bookkeeping (ever_written, aspect
// content, materialized placement / serial, placement owner) and the consumption the old path makes (only its
// image-copy branch consumes the source; P9's conversion pass does not);
// ps31 overwrites every channel of the window (O3). Dry frames count "would".
// NdR4AtResolve (top of RecordResolve): at 274, when RecordResolve will not take the fast swap
// (content_ready false / plan executed / no owner), ps41 is drawn the old way into C before it
// (F0, counted f0_274: the slow path's owner copy into T would otherwise differ from F1); at 812
// F1 if still due (no command after ps31 before it), then the P7 payment (ledger), O5's reads
// right before and after it: the same rendering info, re-checked treatment
// (SameScopeTreatment and not dead), barrier SRO -> COLOR_ATTACHMENT, one 0-draw load-op CLEAR
// scope; a dead-skipped deferral records nothing (the old path recorded no clear); a changed
// treatment is LOST (counted; no NdClearEyeColor in this build).
// NdR4EndFrame (after the loop, outside scopes): a P7 still open is paid ("late"); a ps41 never
// written is counted lost. NdR4FrameExit (scope exit): an open P7 is carried to the next frame's
// start ("carried"; the frame was aborted mid-loop).
//
// EXACTNESS (pixel model in nd_r4_plan_tests.cpp): F1 reads A and I526 unchanged since P5 (planner: no writer
// of A, T, S2 in (ps41, 812) other than 274 / 812; P7 deferred), draws the same command (vertices, constants,
// bindless indices prepared on the walk, the same stock
// pipeline: same attachment formats / mask / samples) into a scope of the same shape (one RGBA8
// at slot 2 + a D32S8 depth: the same FoveationFor status and rate map, the same window). Old
// 812.w after P10 = C.w = code (ps31 is a point copy: commit gate + O2); new 812.w after F1 =
// code; 812.rgb = C.rgb in both. P9 is dead (ps31 writes all four channels of the window: O3).
// I526 gets the same clear later, before any observer (planner + O5). C differs only in .w until
// P12 clears it in both paths.
//
// ---- ORACLE (gta4_quest_nd_r4_oracle N; items gta4_quest_nd_r4_items, negative controls
// gta4_quest_nd_r4_oracle_alt) ---------------------------------------------------------------
// Every N-th planned frame one item (rotating over the enabled and applicable ones), one eye
// (alternating; the right eye through quest_stereo::RightEye twins), compared after the slot fence
// inside the per-eye render area of the scope concerned (on a whole-eye frame the whole eye):
//   o1 (live)  S at ps41: C' <- c528, D' <- d529 (+ debt (a)'s clear when open: the old d529),
//              V right after: ps41 the OLD way into [-, -, C'] + D' (stock pipeline, own scope);
//              after F1 / F0 readback S12 and C': rgba equal in the area; nz / top_nz = non-zero
//              .a of C' in the area / its top row (top_nz > 0 needed in part of the samples).
//              alt 1: no V (C'.a = the G-buffer's RT2.a: ~6.6 % differences expected).
//   o2 (both)  after P10 (before F1): S12 == C (T's image) rgba in the area (X4 on dry frames).
//   o3 (live)  after P10: S' consumed, CLEAR to a sentinel (0x00000000 / 0xFFFFFFFF alternating),
//              ps31 replayed into S'; S' == S12 in the area. alt 2: no replay (sentinel seen).
//   o5 (live)  opened at the deferral (the P7 clear's own area); at 812 right before the payment:
//              B (I526) == A in the area; right after it: B == V7 in the area. alt 3: all three
//              reads at the deferral point (V7 not yet there: after_diff > 0 required).
//   x6 (dry)   right after ps41 (old path): non-zero .a of c528 in the P5 area / top row / image.
//   x10 (dry, whole-eye frames, only when its bit is set: DESTRUCTIVE for that frame) the RT2
//              surface CLEARed to a sentinel before its first attachment (P-2); at ps41 the pixels
//              still holding it (not written by the G-buffer) are counted in the eye / window.
// Items mask: 1 o1, 2 o2, 4 o3, 8 o5, 16 x6, 32 x10; 0 = o1 | o2 | o3 | o5 | x6.
// Scratch images are consumed (1-texel readback) before seeding; replay scopes with a dead-skip treatment are
// skipped (reason=replay-dead).
// Logcat GTA4ND:
//   nd-r4-oracle item=o1|o2|o3|o5|x6|x10 f=.. eye=L|R px=.. win_diff=.. full_diff=.. a_diff=..
//     nz=.. top_nz=.. fsr=.. wframe=0x.. path=f1|f0|old area=x0,y0,x1,y1 first=x,y:a/b alt=..
//   nd-r4-oracle-skip item=.. f=.. reason=..
//
// ---- COUNTERS / PROBE LOGS (every 150 frames while the cvar is non-zero; logcat GTA4ND) -------
//   nd-r4/plan: n=.. bits=0x.. live=.. dry=.. plan=<reason>:<frames>.. latch=<reason>:.. rec=<why>:..
//     skipped=.. f1=.. f0=.. lost=.. p7=deferred:..,p12:..,late:..,carried:..,restack:..,dead:..,
//     lost:.. mat812=..,would:.. p4=owned:..,no_d1:.. treat_ne=.. f1_dead=.. c208_na=.. unimpl=..
//     fold=.. fold_guest_ne=.. fold_fb=<why>:.. fold_shape=<sub-reason>:..
//   nd-r4/nops41: n=.. bits=.. nops41=live:..,comp4:..,comp_miss:..,prefix_miss:..,comp_other:..,
//     prefix_frames:..,no812:..,prefix_scans:.. nops41_gate=<reason>:.. first=[..] (0x20, own line:
//     live = frames whose ps41 was not recorded at all; comp4 = composite draws forced to mode 4;
//     comp_miss = draws reading a nops41 812 that could not be forced - must stay 0 (prefix_miss = those
//     in the next frame's prefix); comp_other = 7756 / 5D2A draws after 812 not reading T, mode kept;
//     comp4 / comp_other / comp_miss count R113 R8 memo misses only (a hit skips BuildSharedConstantKey;
//     its forced mode comes through the memo key); prefix_frames = frames with the prefix watch; no812
//     = nops41 frames that never reached 812; one gate reason per 0x20 frame, live + gates = frames
//     with 0x20; first = the window's first refusing reader / comp_miss)
//   nd-r4: fold shape f=.. why=.. sm=.. p5=[WxH/LWxLH s g c d refl pres temp jit sm ok:mask] p11=[..]
//   nd-r4x/plan: (X5) frames with the full sequence / swaps 768,274,812 planned / no P11 / ps32 /
//     P11 draws / readers of T in (274, 812), of S12 before ps31, of S2 after resolve 20 / frames
//     with a second resolve 20 / whole-eye (wframe & 2) and changed-window (wframe & 8) frames
//   nd-r4x/sampler: (X1) effective sampler key min/mag/mip/aniso/clamp uvw/bias/mip min-max and
//     mip levels of ps41 stages 0 / 1, ps31 stage 0 (+ c208.zw bits, exact), composite stage 0
//   nd-r4x/clear: (X3) clear_color_bits of 768 / 274 / 812, their stereo areas, V7 == V12
//   nd-r4x/place: (X11) the placement owner of S12's key at the frame start (813 expected), the
//     owner of RT2's key at 274 (S2 expected), the swap paths (fast = content_ready) of 768 / 274 /
//     812, materializations into S12 seen (P9)
//
// HOOKS (graphics_system.cpp; one byte / pointer test each while the cvar is 0):
//   * PrepareFrameTextures: NdR4PlanPrepare after NdR3ChainPlanFrame, NdR4PlanCommit after the walk;
//   * RecordNativeFrame: NdR4FrameStart after NdR3ChainFrameStart (+ scope exit NdR4FrameExit);
//     per command NdR4Due -> end the scope, NdR4BeforeCommand (after R3's chain hook); NdR4AtDraw
//     before R3's NdR3D1Ps41 (true: `continue`); NdR4EndFrame after the loop (next to
//     NdR3ChainEndFrame);
//   * RecordResolveClears: NdR4AtResolveClear (colour) before the attachment barrier; RecordResolve:
//     NdR4AtResolve at the top, NdR4NoteSwap after content_ready of a planned swap;
//   * RecordSurfaceMaterialization: NdR4Mat812 after the MarkNativeSurfaceImageUsed calls;
//   * CompleteNativeFrameSlot: NdR4OnSlotCompleted; device teardown: NdR4Release;
//   * nd_r3_plan.inc NdR3D1Defer: the foveation refusal of P4 is skipped while nd_r4_owns_p4_.
//   R4 (pointer tests: nd_r4_cmd_ is null except while ps41' is recorded / its block compared):
//   * shader registration (pixel): NdR4RegisterShader after NdLaRegisterShader (keeps ps41's
//     final SPIR-V); DestroyShaderResources: NdR4DestroyModules after NdLaDestroyModules;
//   * GetOrCreateDrawPipeline: nd_r4_cmd_ == &command -> NdR4Ps41Pipeline;
//   * GetOrCreatePipeline module block: key.nd_light_variant >= kNdR4VariantBase ->
//     NdR4RelocModule (else NdLaEarlyOutModule as before);
//   * BuildSharedConstantKey: nd_r4_cmd_ == &command -> NdR4SharedKey after the colour outputs;
//   * draw path scope begin: NdR4AtScopeBegin after NdR3D3AtScopeBegin, NdR4Ps41Draw after
//     NdR3D3Draw.
//   0x20 (byte test nd_r4_comp4_: false except while the watch runs - a nops41 frame's 812 to its
//   end, the next frame up to its first resolve into T):
//   * BuildSharedConstantKey, after the composite mode, before the bloom-off bit:
//     NdR4CompositeKey (mode 4 for 7756 / 5D2A sampling T);
//   * RecordResolve: NdR4AtResolve also while nd_r4_comp4_ (the prefix watch's end);
//   * quest/cpu/r113_a.inc R113R8Gather: in.composite_filter |= NdR4CompositeMemoBit (0x200).

#include "deferred/nd_r4_plan_logic.h"
#include "deferred/nd_spirv_reloc.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_ps41, 53,  // default 53 = 21 | 0x20 (ps41 not recorded, composite mode 4); 21 (D2 VRS4) with nd_lite
                      "GTA IV/Graphics/Native Renderer",
                      "R4 (quest/deferred/nd_r4.inc), bit mask: 1 "
                      "R4 (P9 removed, P7 deferred to P12, ps41 in its own scope F1 after ps31), "
                      "2 R4 (with 1: ps41' relocation variant first in P11, F1 fallback), "
                      "0x10 P4 as R3 debt (a) (needs gta4_quest_nd_chain & 1), 0x100 dry-run + "
                      "probes X1-X11, 4 R4 (with 1: RT2 straight into S12's image, ps31 removed), "
                      "0x20 (with 1, not bit-exact: ps41 not recorded at all on R4 frames whose 812.a "
                      "readers are only lights and the 7756 / 5D2A composite, which then get mode 4 = "
                      "composite_filter 0; refused with composite_filter 2 / modern shaders). 8 / 0x40 "
                      "not in this build. 0 = today's path. Default 21 = 0x15 (R4 + P4 debt); "
                      "0x35 = default + 0x20")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r4_force_miss, 0, "GTA IV/Graphics/Native Renderer",
                      "R3 D2 at VRS >= 2x2 fault injection: every "
                      "N-th frame with gta4_quest_nd_ps41 1 + 0x10 and gta4_quest_nd_chain & 1 R4 "
                      "misses on purpose (gta4_quest_nd_r4_force_miss_mode) and D2's micro-oracle "
                      "samples that frame (unless mode 8). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r4_force_miss_mode, 1, "GTA IV/Graphics/Native Renderer",
                      "Fault injection mode bits: 1 R4 not live at the latch, 2 R4 refuses at ps41 "
                      "(rec=forced), 4 negative control: the record side ignores D2's ownership of "
                      "D1's drops on the forced frames (the D2 oracle must see full_diff > 0), 8 no "
                      "forced D2 probe (the copy at X is skipped and debt (b) stays open: the "
                      "production path; gta4_quest_nd_chain_oracle samples on its own schedule)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r4_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R4 oracles / probes: every N-th planned frame one item (o1 ps41, o2 "
                      "ps31 copy, o3 P9 dead, o5 P7 moved, x6 ps41 codes, x10 RT2 coverage), one "
                      "eye, compared after the slot fence (logcat GTA4ND nd-r4-oracle). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r4_items, 0, "GTA IV/Graphics/Native Renderer",
                      "R4 oracle items mask: 1 o1, 2 o2, 4 o3, 8 o5, 16 x6, 32 x10 "
                      "(destructive: clears RT2 to a sentinel on a whole-eye frame), 64 g0 (R4 "
                      "frames: C and S before the rename). 0 = 1|2|4|8|16|64")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r4_oracle_alt, 0, "GTA IV/Graphics/Native Renderer",
                      "R4 oracle negative controls: 1 o1 without V, 2 o3 without the ps31 "
                      "replay, 3 o5 'after' read at the deferral point, 4 g0 read after the "
                      "G-buffer (R4: S holds RT2 then - differences required), 5 g0 positive "
                      "control (R4: C at E1 against C after the G-buffer - 0 differences "
                      "required: RT2 went into S). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// NdR4PlanPrepare's planner reads the memo in place.
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r4_plan_ref, 1, "GTA IV/Graphics/Native Renderer",
                      "R4 unpack once (quest/deferred/nd_r4.inc NdR4PlanPrepare): 1 = each command "
                      "of the frame is unpacked once, straight into the plan's dense memo, and every "
                      "scan of NdR4PlanFrame reads it by reference; 0 = old path (memo filled from a "
                      "temporary, a ~370-byte copy of the command on every visit of every scan); 2 = "
                      "check: the new plan is live, the old path also runs on its own memo and the "
                      "plans and every command both built are compared (logcat GTA4ND nd-r4/ref every "
                      "150 frames, bad must stay 0)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
enum : uint32_t {
  kNdR4ItemO1 = 0, kNdR4ItemO2, kNdR4ItemO3, kNdR4ItemO5, kNdR4ItemX6, kNdR4ItemX10, kNdR4ItemG0,
  kNdR4ItemCount
};
constexpr const char* kNdR4ItemNames[kNdR4ItemCount] = {"o1", "o2", "o3", "o5", "x6", "x10", "g0"};
constexpr uint32_t kNdR4ItemsDefault = 0x5Fu;
// R4 counters (nd-r4/rename).
enum : uint32_t {
  kNdR4RnCLatched = 0, kNdR4RnCE1, kNdR4RnCE2, kNdR4RnCPs31, kNdR4RnCExitE2, kNdR4RnCExitUndo,
  kNdR4RnCLost, kNdR4RnCR4Refused, kNdR4RnCExitS2T, kNdR4RnCScope, kNdR4RnCCount
};
constexpr const char* kNdR4RnCNames[kNdR4RnCCount] = {"latched", "e1", "e2", "ps31_skipped", "exit_e2",
                                                      "exit_undo", "lost", "r40_refused", "exit_s2t",
                                                      "scope_mismatch"};
NdR4Rect NdR4RectOf(const VkRect2D& r) {
  NdR4Rect o;
  o.x0 = r.offset.x;
  o.y0 = r.offset.y;
  o.x1 = r.offset.x + int32_t(r.extent.width);
  o.y1 = r.offset.y + int32_t(r.extent.height);
  return o;
}
bool NdR4SameRect(const VkRect2D& a, const VkRect2D& b) {
  return a.offset.x == b.offset.x && a.offset.y == b.offset.y && a.extent.width == b.extent.width &&
         a.extent.height == b.extent.height;
}
// R4 E1 / E2: two objects exchange the image they hold and what travels with it (the fields
// ExecuteResolveSwap moves; NOT the descriptor slots - the plan already moved those for the old
// path, and the exchanges net out by ps31). Member types deduced.
template <typename Surface>
void NdR4ExchangeSurfaces(Surface& a, Surface& b) {
  std::swap(a.resource, b.resource);
  std::swap(a.swap_mip_views, b.swap_mip_views);
  std::swap(a.layout, b.layout);
  std::swap(a.swap_descriptor_lifetime, b.swap_descriptor_lifetime);
}
template <typename Surface, typename Texture>
void NdR4ExchangeSurfaceTexture(Surface& surface, Texture& texture) {
  std::swap(surface.resource, texture.resource);
  std::swap(surface.swap_mip_views, texture.mip_views);
  std::swap(surface.layout, texture.layout);
  std::swap(surface.swap_descriptor_lifetime, texture.descriptor_lifetime);
  texture.identical_resolve.reset();
}
// R4 owner gate: the object is the CURRENT owner of a placement key - the FindPlacementOwner rule
// (entry valid while the object's materialized serial / placement match; an object can be the
// valid owner only of its own materialized_placement). Member types deduced.
template <typename Owners, typename Surface>
bool NdR4OwnsPlacement(const Owners& owners, const Surface* surface) {
  if (!surface) return false;
  const auto it = owners.find(surface->materialized_placement);
  return it != owners.end() && it->second.image == surface &&
         it->second.serial == surface->materialized_serial;
}
static_assert(kNdR4ItemCount == kNdR4OracleItems);
// Counters of the window (nd-r4/plan:).
enum : uint32_t {
  kNdR4CSkipped = 0, kNdR4CF1, kNdR4CF0, kNdR4CLost, kNdR4CP7Deferred, kNdR4CMat812,
  kNdR4CMat812Would, kNdR4CP4Owned, kNdR4CP4NoD1, kNdR4CTreatNe, kNdR4CF1Dead, kNdR4CC208Na,
  kNdR4CUnimpl, kNdR4CSampled, kNdR4CF0Pre, kNdR4CFold, kNdR4CFoldLate, kNdR4CSharedNe,
  kNdR4CPipeNotReady, kNdR4CGuestNe, kNdR4CCount
};
constexpr const char* kNdR4CNames[kNdR4CCount] = {
    "skipped", "f1", "f0", "lost", "p7_deferred", "mat812", "mat812_would", "p4_owned",
    "p4_no_d1", "treat_ne", "f1_dead", "c208_na", "unimpl", "sampled", "f0_274", "fold",
    "f1_late", "shared_ne", "pipe_not_ready", "fold_guest_ne"};
// R4: why a fold frame took F1 at P11's scope begin (fold_fb=<why>:..).
// (load = P11's c812 does not begin with LOAD - a load-op CLEAR / DONT_CARE is a colour write
// before ps41', which the old path and F1 order after the code; mask = the target's slot-0 write
// mask is not exactly A (0x8); mat = a materialization into S12 between ps31 and P11's scope
// begin: F1 is recorded before it, R4's order.)
enum : uint32_t {
  kNdR4FbScope = 0, kNdR4FbPlain, kNdR4FbShape, kNdR4FbTreat, kNdR4FbInputs, kNdR4FbC1a,
  kNdR4FbPipe, kNdR4FbShared, kNdR4FbSnapshot, kNdR4FbLoad, kNdR4FbMask, kNdR4FbMat, kNdR4FbCount
};
constexpr const char* kNdR4FbNames[kNdR4FbCount] = {"scope",  "plain", "shape",     "treat",    "inputs",
                                                    "c1a",    "pipe",  "shared_ne", "snapshot", "load",
                                                    "mask",   "mat"};
// key.nd_light_variant values of R4 (nd_la.inc uses 1..7): the module block dispatches
// variants >= kNdR4VariantBase to NdR4RelocModule.
constexpr uint8_t kNdR4VariantBase = 0x80u;
constexpr uint8_t kNdR4VariantReloc = 0x80u;
// ps41's colour slot at P5 (RT2): the one relocated to P11's slot 0.
constexpr uint32_t kNdR4FoldFrom = 2;
// ps41's final SPIR-V (registration thread) and its relocation modules (recorder thread, lazily).
struct NdR4ShaderStore {
  struct Entry {
    uint64_t hash = 0;
    std::array<std::vector<uint32_t>, 4> spirv;  // stock early / late, override early / late
    std::array<VkShaderModule, 8> modules{};     // index as GetOrCreatePipeline: (EFT ? 4 : 0) + pmv
    std::array<uint8_t, 8> tried{};
  };
  std::mutex mutex;
  std::unordered_map<const void*, Entry> entries;
};
NdR4ShaderStore& NdR4Store() {
  static NdR4ShaderStore store;
  return store;
}
// Record-time refusals at ps41 (rec=<why>).
enum : uint32_t {
  kNdR4RecOpen = 0, kNdR4RecDiag, kNdR4RecShape, kNdR4RecContent, kNdR4RecTex, kNdR4RecZr,
  kNdR4RecDead, kNdR4RecMultiview, kNdR4RecNotEye, kNdR4RecForced, kNdR4RecCount
};
constexpr const char* kNdR4RecNames[kNdR4RecCount] = {"open", "diag", "shape", "content", "tex",
                                                      "zr", "p5dead", "p5mv", "noteye", "forced"};
constexpr uint32_t kNdR4LogFrames = 150;
// O3 / X10 sentinels (RGBA8 bytes / float clear values).
constexpr uint8_t kNdR4X10Sentinel[4] = {0x13, 0x57, 0x9B, 0xDF};

// (The renderer's command / sampler key types are member types: deduced.)
template <typename Command>
uint64_t NdR4PsHash(const Command& c) {
  return c.pipeline_state && c.pipeline_state->pixel_shader_resource
             ? c.pipeline_state->pixel_shader_resource->hash
             : 0;
}
NdR4Key NdR4KeyOf(const SurfaceDescriptor& d) {
  NdR4Key k;
  k.handle = d.handle;
  k.address = d.address;
  k.base = d.base;
  k.width = d.width;
  k.height = d.height;
  return k;
}
template <typename Key>
std::string NdR4SamplerText(const Key& k) {
  return fmt::format("{}/{}/{}/{}/{}{}{}/{}/{}-{}", uint32_t(k.min_filter), uint32_t(k.mag_filter),
                     uint32_t(k.mip_filter), uint32_t(k.aniso_filter), uint32_t(k.clamp_u),
                     uint32_t(k.clamp_v), uint32_t(k.clamp_w), k.lod_bias, k.mip_min_level,
                     k.mip_max_level);
}
std::string NdR4RectText(const VkRect2D& r) {
  return fmt::format("{},{},{},{}", r.offset.x, r.offset.y, r.offset.x + int32_t(r.extent.width),
                     r.offset.y + int32_t(r.extent.height));
}
// The per-eye render areas of an eye scope (null: not an eye scope -> the whole image).
struct NdR4Areas {
  VkRect2D a[2]{};
  bool eye = false;
  bool fsr = false;
  const VkRect2D* get() const { return eye ? a : nullptr; }
};
NdR4Areas NdR4AreasOf(const quest_stereo::ScopeTreatment& t) {
  NdR4Areas out;
  out.eye = t.kind == 1 && !t.dead_skip;
  out.a[0] = t.left_area;
  out.a[1] = t.right_area;
  out.fsr = t.foveated;
  return out;
}
uint8_t NdR4Unorm8(float f) {
  if (!(f > 0.0f)) return 0;  // (NaN -> 0)
  if (f >= 1.0f) return 255;
  return uint8_t(std::lround(f * 255.0f));
}
}  // namespace

// ---------------------------------------------------------------- state --
#include "cx12.h"
#include "cx12_pack.h"
REXCVAR_DECLARE(uint32_t, gta4_quest_nd_gmem_probe);
namespace { extern std::vector<quest_ndp::NdpDraw> g_ndp_frame_draws; }
#if REX_PLATFORM_ANDROID
// CX11Z. Full-eye dynamic-rendering P11 only. Recorder thread and ordered teardown.
namespace cx11zero {
static constexpr uint32_t kVS[] = {
  0x07230203u,0x00010300u,0x000D000Bu,0x0000002Cu,0x00000000u,0x00020011u,0x00000001u,0x0006000Bu,
  0x00000001u,0x4C534C47u,0x6474732Eu,0x3035342Eu,0x00000000u,0x0003000Eu,0x00000000u,0x00000001u,
  0x0007000Fu,0x00000000u,0x00000004u,0x6E69616Du,0x00000000u,0x0000000Bu,0x0000001Bu,0x00040047u,
  0x0000000Bu,0x0000000Bu,0x0000002Au,0x00030047u,0x00000019u,0x00000002u,0x00050048u,0x00000019u,
  0x00000000u,0x0000000Bu,0x00000000u,0x00050048u,0x00000019u,0x00000001u,0x0000000Bu,0x00000001u,
  0x00050048u,0x00000019u,0x00000002u,0x0000000Bu,0x00000003u,0x00050048u,0x00000019u,0x00000003u,
  0x0000000Bu,0x00000004u,0x00020013u,0x00000002u,0x00030021u,0x00000003u,0x00000002u,0x00040015u,
  0x00000006u,0x00000020u,0x00000001u,0x00040017u,0x00000007u,0x00000006u,0x00000002u,0x00040020u,
  0x0000000Au,0x00000001u,0x00000006u,0x0004003Bu,0x0000000Au,0x0000000Bu,0x00000001u,0x0004002Bu,
  0x00000006u,0x0000000Du,0x00000001u,0x0004002Bu,0x00000006u,0x0000000Fu,0x00000002u,0x00030016u,
  0x00000014u,0x00000020u,0x00040017u,0x00000015u,0x00000014u,0x00000004u,0x00040015u,0x00000016u,
  0x00000020u,0x00000000u,0x0004002Bu,0x00000016u,0x00000017u,0x00000001u,0x0004001Cu,0x00000018u,
  0x00000014u,0x00000017u,0x0006001Eu,0x00000019u,0x00000015u,0x00000014u,0x00000018u,0x00000018u,
  0x00040020u,0x0000001Au,0x00000003u,0x00000019u,0x0004003Bu,0x0000001Au,0x0000001Bu,0x00000003u,
  0x0004002Bu,0x00000006u,0x0000001Cu,0x00000000u,0x00040017u,0x0000001Eu,0x00000014u,0x00000002u,
  0x0004002Bu,0x00000014u,0x00000020u,0x40000000u,0x0004002Bu,0x00000014u,0x00000022u,0x3F800000u,
  0x0004002Bu,0x00000014u,0x00000025u,0x3F000000u,0x00040020u,0x00000029u,0x00000003u,0x00000015u,
  0x0005002Cu,0x0000001Eu,0x0000002Bu,0x00000022u,0x00000022u,0x00050036u,0x00000002u,0x00000004u,
  0x00000000u,0x00000003u,0x000200F8u,0x00000005u,0x0004003Du,0x00000006u,0x0000000Cu,0x0000000Bu,
  0x000500C4u,0x00000006u,0x0000000Eu,0x0000000Cu,0x0000000Du,0x000500C7u,0x00000006u,0x00000010u,
  0x0000000Eu,0x0000000Fu,0x000500C7u,0x00000006u,0x00000012u,0x0000000Cu,0x0000000Fu,0x00050050u,
  0x00000007u,0x00000013u,0x00000010u,0x00000012u,0x0004006Fu,0x0000001Eu,0x0000001Fu,0x00000013u,
  0x0005008Eu,0x0000001Eu,0x00000021u,0x0000001Fu,0x00000020u,0x00050083u,0x0000001Eu,0x00000024u,
  0x00000021u,0x0000002Bu,0x00050051u,0x00000014u,0x00000026u,0x00000024u,0x00000000u,0x00050051u,
  0x00000014u,0x00000027u,0x00000024u,0x00000001u,0x00070050u,0x00000015u,0x00000028u,0x00000026u,
  0x00000027u,0x00000025u,0x00000022u,0x00050041u,0x00000029u,0x0000002Au,0x0000001Bu,0x0000001Cu,
  0x0003003Eu,0x0000002Au,0x00000028u,0x000100FDu,0x00010038u,
};
static constexpr uint32_t kFS[] = {
  0x07230203u,0x00010300u,0x000D000Bu,0x0000000Cu,0x00000000u,0x00020011u,0x00000001u,0x0006000Bu,
  0x00000001u,0x4C534C47u,0x6474732Eu,0x3035342Eu,0x00000000u,0x0003000Eu,0x00000000u,0x00000001u,
  0x0006000Fu,0x00000004u,0x00000004u,0x6E69616Du,0x00000000u,0x00000009u,0x00030010u,0x00000004u,
  0x00000007u,0x00040047u,0x00000009u,0x0000001Eu,0x00000000u,0x00020013u,0x00000002u,0x00030021u,
  0x00000003u,0x00000002u,0x00030016u,0x00000006u,0x00000020u,0x00040017u,0x00000007u,0x00000006u,
  0x00000004u,0x00040020u,0x00000008u,0x00000003u,0x00000007u,0x0004003Bu,0x00000008u,0x00000009u,
  0x00000003u,0x0004002Bu,0x00000006u,0x0000000Au,0x00000000u,0x0007002Cu,0x00000007u,0x0000000Bu,
  0x0000000Au,0x0000000Au,0x0000000Au,0x0000000Au,0x00050036u,0x00000002u,0x00000004u,0x00000000u,
  0x00000003u,0x000200F8u,0x00000005u,0x0003003Eu,0x00000009u,0x0000000Bu,0x000100FDu,0x00010038u,
};
struct Program {
  using Device = ui::vulkan::VulkanDevice;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  const Device* owner = nullptr;
  VkDevice handle = VK_NULL_HANDLE;
  VkResult last = VK_NOT_READY;
  uint32_t attempts = 0, step = 0;
  bool Ready(const Device* dev) const {
    return dev && owner == dev && dev->device() == handle && handle && step == 5 &&
           last == VK_SUCCESS && pipeline && layout;
  }
  void Release(const Device* dev) {
    if (owner && dev == owner && handle && dev->device() == handle) {
      const auto& f = dev->functions();
      if (pipeline) f.vkDestroyPipeline(handle, pipeline, nullptr);
      if (layout) f.vkDestroyPipelineLayout(handle, layout, nullptr);
    }
    *this = {};
  }
  bool Prepare(const Device* dev) {
    if (Ready(dev)) return true;
    // A permanent failure disables this pipeline until device teardown.
    if (attempts || !dev || !dev->device()) return false;
    ++attempts;
    owner=dev;
    handle=dev->device();
    const auto& f=dev->functions();
    VkShaderModule vs=VK_NULL_HANDLE,fs=VK_NULL_HANDLE;
    const auto fini=[&](bool ok){
      if (fs) f.vkDestroyShaderModule(handle,fs,nullptr);
      if (vs) f.vkDestroyShaderModule(handle,vs,nullptr);
      if (!ok) {
        if (pipeline) f.vkDestroyPipeline(handle,pipeline,nullptr);
        if (layout) f.vkDestroyPipelineLayout(handle,layout,nullptr);
        pipeline=VK_NULL_HANDLE;layout=VK_NULL_HANDLE;
        if (last==VK_SUCCESS) last=VK_ERROR_INITIALIZATION_FAILED;
      }
      return ok;
    };
    const auto module=[&](VkShaderModule& m,const auto& words) {
      VkShaderModuleCreateInfo ci{};
      ci.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      ci.codeSize=sizeof(words); ci.pCode=words;
      VkShaderModule out=VK_NULL_HANDLE;
      last=f.vkCreateShaderModule(handle,&ci,nullptr,&out);
      if (last!=VK_SUCCESS||!out) return false;
      m=out;
      return true;
    };
    step=1;if (!module(vs,kVS)) return fini(false);
    step=2;if (!module(fs,kFS)) return fini(false);
    step=3;
    VkPipelineLayoutCreateInfo li{};
    li.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    VkPipelineLayout ll=VK_NULL_HANDLE;
    last=f.vkCreatePipelineLayout(handle,&li,nullptr,&ll);
    if (last!=VK_SUCCESS||!ll) return fini(false);
    layout=ll;
    VkPipelineShaderStageCreateInfo shaders[2]{};
    for (uint32_t j=0;j<2;++j){
      shaders[j].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      shaders[j].pName="main";
      shaders[j].module=j?fs:vs;
      shaders[j].stage=j?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{};
    vp.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount=vp.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode=VK_POLYGON_MODE_FILL;rs.cullMode=VK_CULL_MODE_NONE;
    rs.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;rs.lineWidth=1.f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthCompareOp=VK_COMPARE_OP_ALWAYS;ds.maxDepthBounds=1.f;
    ds.front.compareOp=ds.back.compareOp=VK_COMPARE_OP_ALWAYS;
    VkPipelineColorBlendAttachmentState a{};
    a.colorWriteMask=VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo b{};
    b.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    b.attachmentCount=1;b.pAttachments=&a;
    // Same dynamic declarations as native draws and the Direct trigger.
    const VkDynamicState dd[] = {
      VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_DEPTH_BIAS,
      VK_DYNAMIC_STATE_STENCIL_REFERENCE,VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
      VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,VK_DYNAMIC_STATE_BLEND_CONSTANTS
    };
    VkPipelineDynamicStateCreateInfo dy{};
    dy.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dy.dynamicStateCount=7;dy.pDynamicStates=dd;
    const VkFormat fmt=VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo ri{};
    ri.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ri.colorAttachmentCount=1;ri.pColorAttachmentFormats=&fmt;
    ri.depthAttachmentFormat=ri.stencilAttachmentFormat=VK_FORMAT_D32_SFLOAT_S8_UINT;
    VkGraphicsPipelineCreateInfo ci{};
    ci.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    ci.pNext=&ri;ci.stageCount=2;ci.pStages=shaders;ci.pVertexInputState=&vi;
    ci.pInputAssemblyState=&ia;ci.pViewportState=&vp;ci.pRasterizationState=&rs;
    ci.pMultisampleState=&ms;ci.pDepthStencilState=&ds;ci.pColorBlendState=&b;
    ci.pDynamicState=&dy;ci.layout=layout;ci.basePipelineIndex=-1;
    // Use the device table, never a raw loader. WCreateGraphicsPipelines adds VRS where supported.
    // No native pipeline cache sharing with the asynchronous compiler.
    step=4;
    last=f.vkCreateGraphicsPipelines(handle,VK_NULL_HANDLE,1,&ci,nullptr,&pipeline);
    if (last!=VK_SUCCESS||!pipeline) return fini(false);
    step=5;
    return fini(true);
  }
  bool Draw(const Device* dev,VkCommandBuffer cb) const {
    if (!Ready(dev)||!cb) return false;
    const auto& f=dev->functions();
    const VkViewport v{0.f,0.f,1440.f,1488.f,0.f,1.f};
    const VkRect2D r{{0,0},{1440u,1488u}};
    const float blend[4]{};
    f.vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    f.vkCmdSetViewport(cb,0,1,&v);
    f.vkCmdSetScissor(cb,0,1,&r);
    f.vkCmdSetDepthBias(cb,0.f,0.f,0.f);
    f.vkCmdSetStencilReference(cb,VK_STENCIL_FACE_FRONT_AND_BACK,0);
    f.vkCmdSetStencilCompareMask(cb,VK_STENCIL_FACE_FRONT_AND_BACK,0xffu);
    f.vkCmdSetStencilWriteMask(cb,VK_STENCIL_FACE_FRONT_AND_BACK,0);
    f.vkCmdSetBlendConstants(cb,blend);
    f.vkCmdDraw(cb,3,1,0,0);
    return true;
  }
};
} // namespace cx11zero

extern "C" uint32_t Cx247PairV1(
 VkCommandBuffer,VkImage,VkImageView,VkDeviceMemory,uint32_t,
 VkImage,VkImageView,VkDeviceMemory,uint32_t,VkDescriptorSet,uint32_t,uint32_t,uint32_t,uint32_t,VkSampler,uint32_t);
extern "C" uint32_t Cx477PairV1(
 uint32_t,uint32_t,uint32_t,uint64_t,uint64_t*,
 VkCommandBuffer,VkImage,VkImageView,VkDeviceMemory,uint32_t,
 VkImage,VkImageView,VkDeviceMemory,uint32_t,VkDescriptorSet,uint32_t,uint32_t,uint32_t,uint32_t,VkSampler,uint32_t);
extern "C" uint32_t Cx477AdmitV1(
 VkCommandBuffer,uint32_t,uint32_t,uint32_t,uint64_t,uint64_t) noexcept;
namespace cx247 {
inline bool Full(const VkRect2D& a){
 return !a.offset.x&&!a.offset.y&&a.extent.width==1440&&a.extent.height==1488;
}
inline bool Whole(const quest_stereo::ScopeTreatment& t){
 return t.kind==1&&!t.dead_skip&&!t.multiview&&!t.nfg_skip&&Full(t.left_area)&&Full(t.right_area);
}
struct State {
 uint32_t mode{},f{},slot{},p2{},pre{999},sl{},dl{},asked{},why{999},geom{},pub{},same{};
 uint64_t sub{},ga{},gb{},la{},lb{},hash{};
  uint64_t ticket477{};
 VkImage a{},b{};
 VkImageView av{},bv{};
 VkDeviceMemory am{},bm{};
 bool copied{},converted{},pending{},admitted{},drawn{};
};
}
namespace cx252 {
using u=uint32_t;
using U=uint64_t;
static U Ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(
  std::chrono::steady_clock::now().time_since_epoch()).count();}
inline bool Arm(){
 static const bool a=[](){char p[PROP_VALUE_MAX]{};return __system_property_get("debug.gta4.cx252arm",p)==1&&p[0]=='1';}();
 return a;
}
inline u Mode(){
 char p[PROP_VALUE_MAX]{};
 const auto n=__system_property_get("debug.gta4.cx252",p);
 if(!n)return 0;
 if(n==1)switch(p[0]){case '0':case '1':case '2':case '3':case '4':case '8':case '9':return u(p[0]-'0');}
 return 99;
}
struct Local{
 const void* cmd{},*a{},*b{};
 U sub{},dt{},df{},dg{},dh{},start{};
 u f{},m{},slot{},valid{},err{},rr{},saw{},first{},sw{},s2{},stock{},plain{},paid{},reached{};
 bool on{},inside{},ready{},edge{},pub{},main{},T{};
};
struct Stats{
 u mode{},lo{},last{},count{},good{},drop{},stop{},fail{},pre{},why{},geom{},got{},enter{},l{},r{},
  p2{},orig{},cp{},f1{},fold{},rec{},fin{},pay{},gap{},forced{};
 U dt{},df{},dg{},dh{},mx{},hash{};
 void Send(){
   if(!count)return;
   __android_log_print(ANDROID_LOG_WARN,"GTA4ND",
     "CX252 m=%u span=%u,%u n=%u slots=%u,%u ok=%u fb=%u stop=%u gap=%u first=%u/%u/%u/%u/%x/%llx "
     "p2=%u,%u,%u f1=%u,%u,%u chain=%u,%u,%u neg=%u cpu_ns=%llu,%llu,%llu,%llu max=%llu",
     mode,lo,last,count,l,r,good,drop,stop,gap,fail,got,pre,why,geom,(unsigned long long)hash,
     p2,orig,cp,enter,f1,fold,rec,fin,pay,forced,(unsigned long long)dt,(unsigned long long)df,
     (unsigned long long)dg,(unsigned long long)dh,(unsigned long long)mx);
   *this={};
 }
 template<class Z> void Add(const Local& h,const Z& z,bool tripped,bool completed,bool open,u path){
   if(!h.on)return;
   if(count&&mode!=h.m)Send();
   if(!count){lo=h.f;mode=h.m;}
   if(count&&last+1!=h.f)++gap;
   ++count;last=h.f;l+=h.slot==0;r+=h.slot==1;
   dt+=h.dt;df+=h.df;dg+=h.dg;dh+=h.dh;
   if(h.dt+h.df>mx)mx=h.dt+h.df;
   const bool c=h.m==2||h.m==3,k=h.m==3||h.m==4;
   const bool ctl=h.m==8||h.m==9;
   const bool neg=(h.m==8&&z.why==88&&!z.pre)||(h.m==9&&z.pre==199&&z.why==2);
   const bool pending=h.inside||z.pending||open;
   const bool bad=tripped||h.m==99||pending;
   const bool executed=completed&&!pending&&h.reached==1&&h.paid==1&&h.sw==7;
   const bool normal=h.on&&h.valid&&h.pub&&h.main&&!h.err&&h.slot<2;
   const bool chain=normal&&executed&&z.p2==1&&z.converted&&h.stock==u(!c)&&z.copied==c&&
                    z.asked==1&&h.plain==u(!k)&&z.admitted==k&&z.drawn==k&&path==(k?3u:1u);
   // A omits both guards. Transfer-only B executes the stock F1 shader, without running a redundant replacement guard.
   const bool physical=h.T&&h.s2;
   const bool proof=!z.pre&&physical&&(h.m==2||(!z.why&&z.hash==0x646f762d5e62db51ull&&!z.geom));
   const bool hit=!bad&&chain&&(ctl?neg:!h.m||proof);
   if(!hit&&!drop){fail=h.f;got=h.err;pre=z.pre;why=z.why;geom=z.geom;hash=z.hash;}
   stop+=bad;good+=hit;drop+=!hit;forced+=neg;
   p2+=z.p2;orig+=h.stock;cp+=z.copied;enter+=z.asked;f1+=h.plain;fold+=z.drawn;
   rec+=h.sw==7;fin+=completed;pay+=h.paid;
   if(count==60||bad)Send();
 }
};
}
#endif
struct Gta4NativeGraphicsSystem::NdR4State {
#if REX_PLATFORM_ANDROID
  cx11zero::Program p11z{};
  cx247::State z247{};bool trip247=false;
  cx252::Local m252{};cx252::Stats c252{};
#endif
  cx12::Stats cx{};
  cx12::PkStats pk{};
  struct CxBind { const NativeCommand* c;uint32_t j; };
  std::array<CxBind,512> cx_binds{};
  uint32_t cx_bind_count=0;
  bool cx_pending=false;
  bool cxstop=false, cx_plan=false, cx_applied=false;
  const ui::vulkan::VulkanDevice* device = nullptr;
  // --- plan of the frame being prepared / recorded ---
  uint32_t plan_frame = UINT32_MAX;
  uint32_t bits = 0;
  NdR4Plan plan{};
  // The planner's commands, each built at most once per frame (capacity reused across frames).
  std::vector<NdR4Cmd> cmds;
  uint32_t lite_frame = UINT32_MAX;  // B: the plan of this frame read the records (nd_cmd_lite.inc)
  std::vector<uint8_t> cmd_have;
  // gta4_quest_nd_r4_plan_ref 2: the old path's own memo and the window's counters (frames checked,
  // plans differing, commands differing among those both paths built).
  std::vector<NdR4Cmd> ref_cmds;
  std::vector<uint8_t> ref_have;
  uint64_t ref_frames = 0, ref_plan_bad = 0, ref_cmd_bad = 0, ref_cmds_cmp = 0;
  std::string ref_first;  // the window's first difference (field names)
  uint32_t reason = kNdR4RNoPs41;  // after the commit gates
  bool committed = false;
  const NativeCommand* ps41 = nullptr;
  const NativeCommand* ps31 = nullptr;
  const NativeCommand* r768 = nullptr;
  const NativeCommand* r274 = nullptr;
  const NativeCommand* r812 = nullptr;
  const NativeCommand* s2_first = nullptr;
  bool c208_na = false;
  // --- record ---
  uint64_t latch = 0;
  uint32_t frame = UINT32_MAX;
  uint32_t wframe = 0;        // NdEyeWindowFrame bits of the recorded frame
  bool live = false, dry = false;
  enum : uint8_t { kWait = 0, kSkipped, kWritten, kRefused };
  uint8_t stage = kWait;
  uint8_t path = 0;            // 1 F1, 2 F0
  const NativeCommand* cur = nullptr;
  size_t cur_index = SIZE_MAX;
  size_t ps41_index = SIZE_MAX, ps31_index = SIZE_MAX;
  NativeRenderingTarget ps41_target{}, ps31_target{};
  bool ps41_have = false, ps31_have = false;
  quest_stereo::ScopeTreatment p5{}, p10{};
  VkImage a_image = VK_NULL_HANDLE, b_image = VK_NULL_HANDLE;
  NativeTextureImage* a_tex = nullptr;
  NativeTextureImage* t_tex = nullptr;
  bool x6_due = false, o2_due = false, x10_due = false;
  // --- P7 ---
  NdR4P7Ledger ledger;
  struct P7 {
    NativeSurfaceImage* surface = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkClearValue value{};
    uint32_t width = 0, height = 0;
    quest_stereo::ScopeTreatment treat{};
    std::array<uint32_t, 4> bits{};
  } p7;
  // --- R4 fold ---
  bool fold_frame = false;     // live frame with bit 2: F1 waits for P11's scope begin
  bool fold_wait = false;      // after ps31: the next scope begin decides fold / F1
  bool fold_armed = false;     // NdR4AtScopeBegin accepted: NdR4Ps41Draw after vkCmdBeginRendering
  bool f1_late = false;        // the re-record inside P11 failed: F1 at 812 (exact: P11 keeps .a)
  bool pipe_failed = false;    // a ps41' pipeline failed (until the bits change)
  const NativeCommand* p11_first = nullptr;
  NativeRenderingTarget fold_target{};
  uint32_t p5_mask = 0;        // P5's colour attachment mask (NdR4SharedKey)
  bool shared_p5_ok = false;
  std::array<uint8_t, sizeof(NativeSharedConstants)> shared_p5{}, shared_p11{};
  std::array<uint64_t, kNdR4FbCount> fold_fb{};
  std::array<uint64_t, kNdR4ShCount> fold_shape{};  // fold_fb=shape split by sub-reason
  uint32_t shape_logged = 0;   // nd-r4: fold shape lines written (first 2 refusals)
  uint32_t last_bits = 0;
  // --- R4 rename ---
  bool rn = false;              // latched this frame (E1 at s2_first)
  bool rn_e1 = false, rn_e2 = false;
  bool rn_at_ps31 = false;      // E2 point: NdR4Mat812 intercepts S12's materialization
  bool rn_skip_ps31 = false;    // NdR4AtDraw skips ps31
  bool g0_alt_due = false;      // g0 alt 4: read after ps41
  NativeSurfaceImage* rn_s2 = nullptr;   // the S2 / S12 surface objects
  NativeSurfaceImage* rn_s12 = nullptr;
  NativeTextureImage* rn_t = nullptr;    // T (the texture of the planned swaps 274 and 812), at E1
  bool ended = false;                    // NdR4EndFrame ran this frame (else: the P4 trust resets)
  VkImage rn_c = VK_NULL_HANDLE, rn_s = VK_NULL_HANDLE;  // their images at E1 (C, S)
  quest_stereo::ScopeTreatment rn_treat{};  // this frame's eye treatment at E1
  NdR4RenameHistory rn_hist, rn_next;  // the previous recorded frame's P7 / P12; this frame's
  NativeSurfaceImage* rn_hist_s2 = nullptr;
  NativeSurfaceImage* rn_hist_s12 = nullptr;
  uint64_t rn_hist_s2_life = 0, rn_hist_s12_life = 0;
  NativeSurfaceImage* rn_next_s2 = nullptr;
  NativeSurfaceImage* rn_next_s12 = nullptr;
  std::array<uint64_t, kNdR4RenameReasonCount> rn_reasons{};
  std::array<uint64_t, kNdR4RnCCount> rn_cnt{};
  // The window's first refusing command (s2_early / s12_early) and first command touching
  // S12 through another handle; frames / commands with such touches (no refusal).
  std::string rn_first_text, rn_other_text;
  uint64_t rn_other_frames = 0, rn_other_cmds = 0;
  const NativeCommand* rn_first_cmd = nullptr;  // this plan's rename_first / s12_other_first commands
  const NativeCommand* rn_other_cmd = nullptr;
  size_t plan_n = 0;                            // this plan's command count
  // --- R3 D2 at VRS 4: the prepare-time prediction of R4 owning P4 ---
  NdR4P4Trust p4_trust;
  // --- 0x20 (ps41 not recorded; nd_r4_plan_logic.h "0x20") ---
  NdR4NpScan np{};                     // this plan's reader scan
  bool np_prefix_known = false;        // a prefix scan ran (its verdict holds until the next one)
  bool np_prefix_bad = false;
  uint64_t np_counter = 0;             // planned 0x20 frames (the prefix cadence)
  std::array<const NativeCommand*, kNdR4NpMaxComposites> np_comp{};  // the planned composite readers
  uint32_t np_comps = 0;
  bool nops41 = false;                 // this recorded frame: ps41 skipped for good
  bool np_812 = false;                 // ... and its 812 was reached (T holds the stipple .a from there)
  uint64_t np_t = 0;                   // T's generation of this recorded frame (plan.t)
  // The record-time watch (nd_r4_plan_logic.h NdR4NpWatch; nd_r4_comp4_ = npw.Active(); NdR4CompositeKey /
  // NdR4CompositeMemoBit test T = npw.t):
  // kNdR4NpWatchAfter812 from this frame's 812 to its end; kNdR4NpWatchPrefix from the start of the frame
  // after a nops41 frame's 812 up to its first resolve into T (or its planned 768) - T still holds the
  // stipple .a there. Not between 768 and 812 (T = I526, then C - ps31 reads it: not an 812 reader).
  NdR4NpWatch npw;
  std::array<uint64_t, kNdR4NpReasonCount> np_reasons{};  // window: one per 0x20 frame (ok = live)
  uint64_t np_comp4 = 0, np_comp_miss = 0, np_comp_other = 0, np_prefix_scans = 0;
  uint64_t np_prefix_frames = 0, np_prefix_miss = 0, np_no812 = 0;
  std::string np_first;                // the window's first refusing reader / first comp_miss
  // Fault injection (gta4_quest_nd_r4_force_miss): this frame's mode bits, the schedule counter;
  // in the log window the scheduled frames and the injections actually applied (the latch reason
  // `forced`, the ps41 refusal rec=forced - not when R4 was not planned / committed, an old path
  // or D4 frame took the latch first, or ps41 was refused for another reason first).
  uint32_t force = 0;
  uint64_t force_counter = 0, force_sched = 0, forced = 0;
  // --- scratch: Zr, O1 C' / D', O3 S' ---
  nd_dr::Image zr, c1, d1, s3;
  // --- counters (window) ---
  uint64_t frames = 0, live_frames = 0, dry_frames = 0;
  std::array<uint64_t, kNdR4ReasonCount> plan_reasons{}, latch_reasons{};
  std::array<uint64_t, kNdR4RecCount> rec{};
  std::array<uint64_t, kNdR4CCount> c{};
  std::array<uint64_t, kNdR4P7PointCount> p7_paid_seen{};
  uint64_t p7_dead_seen = 0, p7_lost_seen = 0;
  bool active = false;
  // --- X5 census (window sums) ---
  struct X5 {
    uint64_t planned = 0, swaps = 0, nop11 = 0, ps32 = 0, p11_draws = 0, readers_t = 0,
             readers_s12 = 0, readers_s2 = 0, second_r20 = 0, whole = 0, changed = 0;
  } x5;
  // --- X1 / X3 / X11 (latest values of the window) ---
  std::string x1_ps41, x1_ps31, x1_comp;
  std::array<std::string, 3> x3_bits;   // 768, 274, 812
  std::array<std::string, 3> x3_area;
  std::array<std::array<uint32_t, 4>, 3> x3_raw{};
  std::array<bool, 3> x3_seen{};
  uint64_t x11_s12_813 = 0, x11_s12_self = 0, x11_s12_none = 0;
  uint64_t x11_rt2_s2 = 0, x11_rt2_other = 0, x11_mat812 = 0;
  std::array<std::array<uint64_t, 2>, 3> x11_ready{};  // [768/274/812][slow, fast]
  uint32_t x11_s12_handle = 0;
  bool x_log_due = false;
  // --- oracle ---
  struct Oracle {
    uint64_t counter = 0, samples = 0;
    NdR4OracleSchedule schedule;  // rotation + per-item sample counters (eye, O3 sentinel)
    uint32_t armed = kNdR4ItemCount;  // this frame's item
    uint32_t alt = 0;
    bool failed = false;
    NativeUploadBuffer buffer{};
    bool coherent = true;
    VkDeviceSize consume_off = 0;
    // sample being built / pending
    bool building = false, pending = false;
    uint32_t pending_slot = 0;
    uint64_t pending_latch = 0;
    uint32_t frame = 0, item = 0, eye = 0, width = 0, height = 0;
    VkRect2D area{};
    bool fsr = false;
    uint32_t wframe = 0;
    std::array<VkDeviceSize, 4> part{};
    uint32_t parts = 0;
    VkDeviceSize part_bytes = 0;
    std::array<uint8_t, 4> v7{};
    uint32_t sentinel = 0;
    std::string note;
    bool o1_ref = false;      // C' holds the old ps41 output (V ran)
    bool alpha_only = false;  // compare .a only (O1 read after P11: fold / F1 at 812)
    uint32_t k = 0;           // this sample's index among its item's samples (schedule.Begin)
  } o;
};

// ---------------------------------------------------------------- plan --
// The planner's access over the walk's commands: guest keys, generations, the recorder's attachment rule. Each
// command is built at most once per frame (memo; the planner scans some ranges twice) and the ps41 search only
// reads the shader hashes (the plan ran several full-frame passes). B (nd_cmd_lite.h): with `lite` (this frame's
// records, accepted by NdLitePlanBegin: their pointer array is the walk's) is_ps41 is the worker's
// first_ps41_vs20 hint (the same predicate in command order, exact for the plan's first-hit search; a negative-
// control copy carries the hint its corrupted records imply, so the control runs this very branch) and Build
// rebuilds the record with NdR4BuildOne's gating; a record naming another command falls back.
struct Gta4NativeGraphicsSystem::NdR4Access {
  const std::vector<NativeCommand*>* commands;
  const Gta4NativeGraphicsSystem* gs;
  std::vector<NdR4Cmd>* memo;
  std::vector<uint8_t>* have;
  const NdLiteView* lite = nullptr;
  // gta4_quest_nd_r4_plan_ref: true = Build constructs the command straight in its memo slot
  // (guaranteed elision of Build's prvalue; NdR4Cmd is trivially destructible and has no const /
  // reference members, so the slot is transparently replaced); false = the old assignment from a
  // temporary. The same pure builder on the same command either way.
  bool in_place = true;
  size_t size() const { return commands->size(); }
  // The two descriptors share a GuestPlacementKey (the recorder's EDRAM alias
  // rule: materialization, resolve content source, resolve clear target); undecodable: true.
  bool same_place(const NdR4Key& d, const NdR4Key& k, bool depth) const {
    if ((d.address ^ k.address) & 0x7FFu) return false;
    SurfaceDescriptor da{}, db{};
    da.handle = d.handle, da.base = d.base, da.address = d.address, da.width = d.width, da.height = d.height;
    db.handle = k.handle, db.base = k.base, db.address = k.address, db.width = k.width, db.height = k.height;
    GuestSurfaceView va{}, vb{};
    const bool oa = DecodeGuestSurfaceView(da, depth, va), ob = DecodeGuestSurfaceView(db, depth, vb);
    return !oa || !ob || GetGuestPlacementKey(va) == GetGuestPlacementKey(vb);
  }
  bool is_ps41(size_t i) const {
    if (lite) return NdLiteHintPs41Vs20(*lite, i);
    const NativeCommand& c = *(*commands)[i];
    if (c.type != CommandType::kDrawPrimitive && c.type != CommandType::kDrawPrimitiveUp &&
        c.type != CommandType::kDrawIndexedPrimitive)
      return false;
    return c.pipeline_state && c.pipeline_state->pixel_shader_resource &&
           c.pipeline_state->vertex_shader_resource &&
           c.pipeline_state->pixel_shader_resource->hash == kNdR4Ps41 &&
           c.pipeline_state->vertex_shader_resource->hash == kNdR4Vs20;
  }
  const NdR4Cmd& at(size_t i) const {
    // The in-place construction below skips the old slot's destructor.
    static_assert(std::is_trivially_destructible_v<NdR4Cmd>, "NdR4Access::at in_place needs a trivial ~NdR4Cmd");
    if (!(*have)[i]) {
      if (in_place)
        ::new (static_cast<void*>(&(*memo)[i])) NdR4Cmd(Build(i));
      else
        (*memo)[i] = Build(i);
      (*have)[i] = 1;
    }
    return (*memo)[i];
  }
  NdR4Cmd Build(size_t i) const {
    const NativeCommand* c = (*commands)[i];
    const auto full = [&] {
      NdR4Cmd out;
      gs->NdR4BuildOne(*c, out);
      return out;
    };
    if (lite) return NdLiteAtR4(*lite, i, c, full);
    return full();
  }
};

namespace {
// The old path of gta4_quest_nd_r4_plan_ref (0, and the reference of 2) - the same access, at(i) by
// value, so every scan visit copies the command as NdR4PlanFrame did before it bound at(i) by
// reference. (A template so the renderer's private nested access is never named here.)
template <typename Access>
struct NdR4CopyAccess {
  const Access* a;
  size_t size() const { return a->size(); }
  bool same_place(const NdR4Key& d, const NdR4Key& k, bool depth) const { return a->same_place(d, k, depth); }
  bool is_ps41(size_t i) const { return a->is_ps41(i); }
  NdR4Cmd at(size_t i) const { return a->at(i); }
};
}  // namespace

// One command of the planner (NdR4Access::Build; the B self-check compares the records with it).
template <typename Out>
void Gta4NativeGraphicsSystem::NdR4BuildOne(const NativeCommand& c, Out& out) const {
  out = Out{};
  switch (c.type) {
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawPrimitiveUp:
    case CommandType::kDrawIndexedPrimitive:
    case CommandType::kClear: {
      out.kind = c.type == CommandType::kClear ? NdR4Kind::kClear : NdR4Kind::kDraw;
      if (!c.pipeline_state) break;
      const NativePipelineState& ps = *c.pipeline_state;
      out.ps = ps.pixel_shader_resource ? ps.pixel_shader_resource->hash : 0;
      out.vs = ps.vertex_shader_resource ? ps.vertex_shader_resource->hash : 0;
      out.depth = NdR4KeyOf(ps.depth_stencil);
      for (uint32_t i = 0; i < 4 && i < kRenderTargetCount; ++i) out.color[i] = NdR4KeyOf(ps.render_targets[i]);
      if (out.kind == NdR4Kind::kDraw || c.bytes.size() >= sizeof(ClearCommand)) {
        const NativeAttachmentUsage usage = GetRenderingTargetUsage(c);
        out.color_used = uint8_t(usage.color_attachment_mask & 0xFu);
        out.depth_used = usage.depth_stencil_aspects != 0;
        out.write_mask = usage.color_write_mask;
      }
      if (out.kind != NdR4Kind::kDraw) break;
      for (uint32_t s = 0; s < c.textures.size() && s < kNdR4MaxTex; ++s) {
        if (!(c.used_texture_mask & (1u << s)) || !c.textures[s]) continue;
        out.tex[s] = c.textures[s]->generation;
        out.used_texture_mask |= 1u << s;
      }
      const NativeFixedFunctionState& f = c.fixed_function_state;
      for (uint32_t t = 0; t < 4; ++t) {
        if (!(out.color_used & (1u << t))) continue;
        const NativeBlendControlState b = DecodeNativeBlendControl(f.blend_controls[t]);
        if (b != kNativeBlendControlIdentity) out.blend = true;
        for (const uint32_t factor : {b.source_color, b.destination_color, b.source_alpha,
                                      b.destination_alpha})
          if (factor == 10u || factor == 11u || factor == 16u)
            out.dst_alpha = true;  // DST_ALPHA / 1 - DST_ALPHA / SRC_ALPHA_SATURATE
      }
      out.alpha_test = f.alpha_test_enable != 0;
      out.a2c = f.alpha_to_mask_enable != 0;
      out.clip_planes = f.user_clip_plane_enable_mask != 0;
      out.ds_effect = !NdR3D1aNoDepthStencilEffect(NdR3StateOf(f));
      // (msaa: the recorder's samples are checked at ps41 / by the swaps' single-sample rule)
      break;
    }
    case CommandType::kResolve: {
      out.kind = NdR4Kind::kResolve;
      if (c.bytes.size() < sizeof(ResolveCommand)) break;
      ResolveCommand r;
      std::memcpy(&r, c.bytes.data(), sizeof(r));
      out.flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
      out.source = NdR4KeyOf(r.source);
      out.exp0 = !r.parameters_valid && NativeResolveExponent(out.flags) == 0;
      const uint32_t index = out.flags & 7u;
      if (c.pipeline_state) {
        out.clear_depth = NdR4KeyOf(c.pipeline_state->depth_stencil);
        out.clear_color = index < kRenderTargetCount ? NdR4KeyOf(c.pipeline_state->render_targets[index])
                                                     : out.source;
      } else {
        out.clear_color = out.source;
      }
      out.destination = c.resolve_destination ? c.resolve_destination->generation : 0;
      break;
    }
    case CommandType::kDepthSurfaceHandoff: {
      out.kind = NdR4Kind::kHandoff;
      if (c.bytes.size() >= sizeof(DepthSurfaceHandoffCommand)) {
        DepthSurfaceHandoffCommand h;
        std::memcpy(&h, c.bytes.data(), sizeof(h));
        out.handoff_destination = NdR4KeyOf(h.destination);
      }
      out.handoff_source = c.depth_handoff_source ? c.depth_handoff_source->generation : 0;
      break;
    }
    default:
      break;
  }
}

// PrepareFrameTextures, after NdR3ChainPlanFrame and before the walk.
void Gta4NativeGraphicsSystem::NdR4PlanPrepare(const std::vector<NativeCommand*>& commands,
                                               uint32_t submitted_frame) {
  // Preserve the requested filter; skip the no-ps41 reader census too.
  const uint32_t bits = REXCVAR_GET(gta4_quest_nd_ps41) & kNdR4Known &
      (REXCVAR_GET(gta4_quest_composite_filter) == 0 ? ~0u : ~uint32_t(kNdR4NoPs41));
  if (!bits && !nd_r4_) return;
  if (!nd_r4_) nd_r4_ = std::make_shared<NdR4State>();
  NdR4State& s = *nd_r4_;
  s.bits = bits;
  s.plan_frame = submitted_frame;
#if REX_PLATFORM_ANDROID
  if(s.z247.pending)s.trip247=true;
  s.z247={};s.m252={};
  if(cx252::Arm()){
    auto& w=s.m252;w.on=true;w.f=submitted_frame;w.m=cx252::Mode();
    s.z247.f=submitted_frame;
    if(w.m<10&&bits==0x35u&&!s.trip247)s.z247.mode=w.m;
  }
#endif
  s.cx_bind_count=0;s.cx_pending=false;
  s.cx_plan=s.cx_applied=false;
  // debug.gta4.cx12 0 / unset = today, 1 = apply (PS41 skipped when the frame's only extra T readers are proven PS12
  // .xy readers), 2 = check only, 3 = inject a refusal (Fake). LOOK-CHANGING vs today's night frames (composite mode 3
  // -> 4): a menu row, default OFF.
  uint32_t mode12=0;
#if defined(__ANDROID__)
  char cxprop[PROP_VALUE_MAX]{};
  mode12=__system_property_get("debug.gta4.cx12",cxprop)==1 &&
         cxprop[0]>='1' && cxprop[0]<='3'?uint32_t(cxprop[0]-'0'):0u;
#endif
  if (s.cx.mode!=mode12) {
    NdLog(fmt::format("CX12 switch {} -> {} bits={:#x} stop={}",s.cx.mode,mode12,bits,s.cxstop?1:0));
    s.cx={};s.cx.mode=mode12;s.pk={};
  }
  ++s.cx.frames;
  s.committed = false;
  s.ps41 = s.ps31 = s.r768 = s.r274 = s.r812 = s.s2_first = s.p11_first = nullptr;
  s.reason = kNdR4RNoPs41;
  if (!bits) return;
  s.device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
  if (s.cmds.size() < commands.size()) s.cmds.resize(commands.size());
  s.cmd_have.assign(commands.size(), 0);
  // B (nd_cmd_lite.inc): the records of this frame when the recorder accepted them.
  // 1 / 2 the memo is filled in place and read by reference; 0 the old path (assignment from a
  // temporary, a by-value copy on every scan visit).
  const uint32_t plan_ref = REXCVAR_GET(gta4_quest_nd_r4_plan_ref);
  NdR4Access access{&commands, this, &s.cmds, &s.cmd_have, nd_lite_view_};
  access.in_place = plan_ref != 0;
  s.lite_frame = nd_lite_view_ ? submitted_frame : UINT32_MAX;
  // The X5 census / X10's first S2 command only for the dry-run (they scan the whole frame).
  const bool census = (bits & kNdR4Dry) != 0, rename = (bits & kNdR4Rename) != 0;
  if (plan_ref)
    s.plan = NdR4PlanFrame(access, census, rename);
  else
    s.plan = NdR4PlanFrame(NdR4CopyAccess<NdR4Access>{&access}, census, rename);
  if (plan_ref >= 2) [[unlikely]] {
    // Check: the old path on its own memo (the live memo above is the plan's; the recorder's
    // rename diagnostics read it), then the plans and every command both paths built.
    if (s.ref_cmds.size() < commands.size()) s.ref_cmds.resize(commands.size());
    s.ref_have.assign(commands.size(), 0);
    NdR4Access old_access{&commands, this, &s.ref_cmds, &s.ref_have, nd_lite_view_};
    old_access.in_place = false;
    const NdR4Plan old_plan = NdR4PlanFrame(NdR4CopyAccess<NdR4Access>{&old_access}, census, rename);
    ++s.ref_frames;
    if (const int e = NdLiteEqR4Plan(s.plan, old_plan); e >= 0) {
      ++s.ref_plan_bad;
      if (s.ref_first.empty()) s.ref_first = fmt::format("plan.{} f={}", kNdLiteR4PlanFields[e], submitted_frame);
    }
    for (size_t i = 0; i < commands.size(); ++i) {
      if (s.cmd_have[i] != s.ref_have[i]) {  // the two paths visited other commands
        ++s.ref_cmd_bad;
        if (s.ref_first.empty()) s.ref_first = fmt::format("cmd.visited i={} f={}", i, submitted_frame);
        continue;
      }
      if (!s.cmd_have[i]) continue;
      ++s.ref_cmds_cmp;
      if (const int e = NdLiteEqR4(s.cmds[i], s.ref_cmds[i]); e >= 0) {
        ++s.ref_cmd_bad;
        if (s.ref_first.empty()) s.ref_first = fmt::format("cmd.{} i={} f={}", kNdLiteR4Fields[e], i, submitted_frame);
      }
    }
  }
  s.reason = s.plan.reason;
  const auto ptr = [&](size_t i) -> const NativeCommand* {
    return i != kNdR4None && i < commands.size() ? View(commands, i) : nullptr;
  };
  s.ps41 = ptr(s.plan.ps41);
  s.ps31 = ptr(s.plan.ps31);
  s.r768 = ptr(s.plan.r768);
  s.r274 = ptr(s.plan.r274);
  s.r812 = ptr(s.plan.r812);
  s.s2_first = ptr(s.plan.s2_first);
  s.p11_first = ptr(s.plan.p11_first);
  // R4 diagnostics (described at the latch, where the window's counters live).
  s.plan_n = commands.size();
  s.rn_first_cmd = ptr(s.plan.rename_first);
  s.rn_other_cmd = ptr(s.plan.s12_other_first);
  // 0x20: the readers of 812 (nd_r4_plan_logic.h NdR4NoPs41Readers). The tail (812, n) is mostly in the
  // memo already when the R4 scans ran (rename_tail_dirty); the prefix [0, 768) is when they passed.
  s.np = NdR4NpScan{};
  s.np_comps = 0;
  s.np_comp.fill(nullptr);
  if ((bits & (kNdR4Core | kNdR4NoPs41)) == (kNdR4Core | kNdR4NoPs41) && s.plan.reason == kNdR4Ok) {
    const bool memo_ready = rename && s.plan.rename_reason == kNdR4RnOk;
    const bool prefix = NdR4NpPrefixDue(memo_ready, s.np_prefix_known, s.np_counter++);
    s.np = plan_ref ? NdR4NoPs41Readers(access, s.plan, prefix)
                    : NdR4NoPs41Readers(NdR4CopyAccess<NdR4Access>{&access}, s.plan, prefix);
    // Retry only the original PS12 reader refusal. Keep every pre-existing refusal and redo the prefix scan.
    if(s.np.reason==kNdR4NpReader && s.np.first_ps==cx12::kPs) {
      ++s.cx.retry;
      if(s.cx.mode && !s.cxstop && bits==0x35u) {
        uint32_t proven=0;
        auto extra=[&](size_t i,const NdR4Cmd& c) {
          if(c.ps!=cx12::kPs || !s.plan.t || i<=s.plan.r812)return false;
          ++s.cx.read;
          const auto* cmd=ptr(i);
          if(!cmd || !cmd->pipeline_state || cmd->temporal_composite_mode || c.tex[2]!=s.plan.t ||
             c.used_texture_mask!=cx12::kPM || (c.vs!=cx12::kVs3 && c.vs!=cx12::kVs6)) {
            ++s.cx.why[cx12::Stages];return false;
          }
          const auto& pp=cmd->pipeline_state;
          auto* vs=pp->vertex_shader_resource;auto* ps=pp->pixel_shader_resource;
          cx12::Reason why=cx12::Check(*cmd,s.plan.t);
          if(why==cx12::Ok && c.vs!=vs->hash)why=cx12::Key;
          if(!s.cx.debug && ps && vs) {
            NdLog(fmt::format("CX12 witness mode={} f={} n={} vs={:016X}/{:016X} ps={:016X}/{:016X}/{:016X} "
                             "masks={:#x}/{:#x}/{:#x} t2={} why={}",s.cx.mode,submitted_frame,i,vs->hash,
                             vs->module_code_hashes[0],ps->hash,ps->module_code_hashes[0],ps->module_code_hashes[1],
                             vs->used_texture_mask,ps->used_texture_mask,cmd->used_texture_mask,c.tex[2]==s.plan.t?1:0,
                             unsigned(why)));
            s.cx.debug=true;
          }
          if(why==cx12::Ok && s.cx.mode==3)why=cx12::Fake;
          ++s.cx.why[why];
          if(why!=cx12::Ok)return false;
          ++proven;
          if(c.vs==cx12::kVs6)++s.cx.v6;else ++s.cx.v3;
          return true;
        };
        auto retry=NdR4NoPs41Readers(access,s.plan,true,extra);
        const bool cx_ready=retry.reason==kNdR4NpOk && retry.prefix_scanned && proven;
        static_assert(uint32_t(kQuestNdpCarrierCommand)==63u && uint32_t(kQuestLeanFlushCommand)==62u);
        const auto prior_pk=s.pk.refused;
        const auto high=cx_ready?cx12::AllReaders(access,s.plan,ptr,g_ndp_frame_draws,
          [&](const auto& d){return NdpRecordOf(d);},s.pk,submitted_frame,proven,
          [&](const NativeCommand* cmd,uint32_t j) {
            if(s.cx_bind_count>=s.cx_binds.size())return false;
            s.cx_binds[s.cx_bind_count++]={cmd,j};
            return true;
          }):cx12::Ok;
        if (s.pk.refused>prior_pk && prior_pk==0 && s.pk.idx<access.size()) {
          const auto& z=access.at(s.pk.idx);
          const auto* c=ptr(s.pk.idx);
          const auto* pp=c && c->pipeline_state ? c->pipeline_state.get() : nullptr;
          const auto* px=pp ? pp->pixel_shader_resource : nullptr;
          const auto* vx=pp ? pp->vertex_shader_resource : nullptr;
          NdLog(fmt::format("CXROLE f={} first={} win={} idx={} j={} g={} r812={} count={} kind={} ct={} mask={:X} rem={:X} "
            "ps={:016X} vs={:016X} light={} comp={} psm={:X} pso={:X} vsm={:X} vso={:X} mdl={:016X}/{:016X} "
            "t0={} t1={} t2={} t3={} t4={} t5={} t6={} t7={}",
            s.pk.at,s.pk.first,s.pk.win,s.pk.idx,s.pk.slot,s.plan.t,s.plan.r812,access.size(),uint32_t(z.kind),
            c ? uint32_t(c->type):~0u,c ? c->used_texture_mask:0u,z.used_texture_mask,z.ps,z.vs,
            int(NdR4IsLightPs(z.ps)),int(NdR4IsMode4Composite(z.ps)),px?px->used_texture_mask:0u,
            px?px->override_used_texture_mask:0u,vx?vx->used_texture_mask:0u,vx?vx->override_used_texture_mask:0u,
            px?px->module_code_hashes[0]:0ull,px?px->module_code_hashes[1]:0ull,
            z.tex[0],z.tex[1],z.tex[2],z.tex[3],z.tex[4],z.tex[5],z.tex[6],z.tex[7]));
        }
        if(high!=cx12::Ok)++s.cx.why[high];
        if(cx_ready && high==cx12::Ok) {
          s.cx_pending=true;
          ++s.cx.accept;
          if(s.cx.mode==1) {
            s.np=retry;
            s.cx_plan=true;
          }
        } else ++s.cx.decline;
      }
    }
    if (s.np.prefix_scanned || s.np.reason == kNdR4NpPrefix) {
      ++s.np_prefix_scans;
      s.np_prefix_known = true;
      s.np_prefix_bad = s.np.reason == kNdR4NpPrefix;
    }
    for (uint32_t k = 0; k < s.np.composites && k < kNdR4NpMaxComposites; ++k) s.np_comp[k] = ptr(s.np.composite[k]);
    s.np_comps = std::min(s.np.composites, kNdR4NpMaxComposites);
    if (s.np.first != kNdR4None && s.np_first.empty())
      s.np_first = fmt::format("{} f{} #{} ps={:016X}", kNdR4NpReasonNames[s.np.reason], submitted_frame,
                               s.np.first, s.np.first_ps);
  }
}

// PrepareFrameTextures, after the walk (the frame's resolve swaps are planned).
void Gta4NativeGraphicsSystem::NdR4PlanCommit(uint32_t submitted_frame) {
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
  if (!s.bits || s.plan_frame != submitted_frame) return;
  s.committed = true;
  s.c208_na = false;
  NdR4CommitFacts f;
  const auto swapped = [&](const NativeCommand* c) {
    return c && c->resolve_swap < planned_resolve_swaps_.size() &&
           planned_resolve_swaps_[c->resolve_swap].command == c;
  };
  f.swap768 = swapped(s.r768);
  f.swap274 = swapped(s.r274);
  f.swap812 = swapped(s.r812);
  // ps31: effective sampler of stage 0 on T, c208.zw.
  if (s.ps31 && s.ps31->textures[0]) {
    const auto it = native_texture_images_.find(s.ps31->textures[0]->generation);
    NativeTextureImage* t = it != native_texture_images_.end() ? it->second.get() : nullptr;
    if (t) {
      NativeSamplerKey key{};
      GetOrCreateSampler(s.ps31->texture_fetches[0], t, &key);
      f.ps31_point = t->mip_levels == 1 && key.min_filter == xenos::TextureFilter::kPoint &&
                     key.mag_filter == xenos::TextureFilter::kPoint &&
                     key.mip_filter == xenos::TextureFilter::kPoint &&
                     key.aniso_filter == xenos::AnisoFilter::kDisabled;
      const ConstantStateVersion* pc =
          s.ps31->shader_state ? s.ps31->shader_state->pixel_constants.get() : nullptr;
      const auto bytes = pc ? pc->materialized : nullptr;
      constexpr size_t kC208 = 208u * 16u;
      if (bytes && bytes->size() >= kC208 + 16 &&
          (!pc->materialized_bytes || pc->materialized_bytes >= kC208 + 16)) {
        uint32_t z = 0, w = 0;
        std::memcpy(&z, bytes->data() + kC208 + 8, 4);
        std::memcpy(&w, bytes->data() + kC208 + 12, 4);
        // (Materialized constants are in guest byte order, as BindCommonDrawState's ring check.)
        f.ps31_c208 = NdR4C208Exact(__builtin_bswap32(z), __builtin_bswap32(w), t->width, t->height);
      } else {
        f.ps31_c208 = true;  // not available on the recorder: admitted, counted (O2 checks the copy)
        s.c208_na = true;
      }
    }
  }
  // D4 actually planned this frame (its plan + walk ran before this commit), not merely its cvar bit: a D4
  // refused this frame (r_fovea at VRS 4 - the default menu level -, no resolve 16, ...) no longer turns R4
  // off. The record latch (NdR4FrameStart below) already used the plan (nd_r3_chain_frame_ & 4).
  f.d4_planned = (nd_r3_chain_ && nd_r3_chain_->plan_frame == submitted_frame && nd_r3_chain_->d4.planned) ||
                 NdR3DebtOpen(kNdR3DebtD) || NdR3DebtOpen(kNdR3DebtE);
  s.reason = NdR4CommitGates(s.plan, f);
  if (s.cx_pending) {
    s.cx_pending=false;
    ++s.pk.page_tries;
    const auto verify = [&]()->uint32_t {
      if (s.reason!=kNdR4Ok || !s.r812 || !f.swap812 || !s.cx_bind_count ||
          s.cx_bind_count>s.cx_binds.size())return 1;
      if (native_descriptor_backend_!=NativeDescriptorBackend::kIndexed || !native_descriptor_paging_ ||
          REXCVAR_GET(gta4_quest_nd_gmem_probe))return 2;
      const auto& swap=planned_resolve_swaps_[s.r812->resolve_swap];
      const auto* t=swap.texture;
      if (!t || !t->source || !t->resource.view || t->source->generation!=s.plan.t || t->source->packed_depth_source ||
          t->format!=VK_FORMAT_R8G8B8A8_UNORM || t->view_type!=VK_IMAGE_VIEW_TYPE_2D ||
          t->aspect!=VK_IMAGE_ASPECT_COLOR_BIT || t->mip_levels!=1 || t->samples!=VK_SAMPLE_COUNT_1_BIT ||
          swap.executed || swap.slots_swapped || !swap.surface)return 3;
      const auto same=[](VkComponentSwizzle x,VkComponentSwizzle self){
        return x==VK_COMPONENT_SWIZZLE_IDENTITY || x==self;
      };
      if (!same(t->view_components.r,VK_COMPONENT_SWIZZLE_R) || !same(t->view_components.g,VK_COMPONENT_SWIZZLE_G) ||
          !same(t->view_components.b,VK_COMPONENT_SWIZZLE_B) || !same(t->view_components.a,VK_COMPONENT_SWIZZLE_A))return 4;
      const auto it=prepared_texture_views_.find(swap.texture);
      if(it==prepared_texture_views_.end())return 5;
      for(uint32_t k=0;k<s.cx_bind_count;++k) {
        const auto& b=s.cx_binds[k];
        if(!b.c || b.c->temporal_scene_binding || b.c->temporal_composite_mode)return 6;
        const auto err=cx12::PkPageProof(*b.c,b.j,s.plan.t,native_descriptor_pages_,it->second);
        if(err) return err;
        ++s.pk.page_slots;
        s.pk.page_ps14+=b.j==4;
      }
      return 0;
    };
    const uint32_t why=verify();
    if(!why)++s.pk.page_ok;
    else {
      if(!s.pk.page_why)s.pk.page_why=why;
      ++s.cx.why[cx12::Alias];
      // AllReaders passed the logical checks. Preserve that separate statistic,
      // but decline the optimization before the ps41 gate for the current frame.
      if(s.cx.accept)--s.cx.accept;
      ++s.cx.decline;
      if(s.cx_plan){s.np.reason=kNdR4NpReader;s.cx_plan=false;}
    }
  }
}

// ---------------------------------------------------------------- frame --
// RecordNativeFrame, after NdR3ChainFrameStart (old_path known), before the first command.
void Gta4NativeGraphicsSystem::NdR4FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  nd_r4_frame_ = 0;
  nd_r4_owns_p4_ = false;
  nd_r4_comp4_ = false;
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
  // 0x20: the previous recorded frame's 812 put the stipple .a into T - this frame's draws before its first
  // resolve into T read it (the prefix): watched whatever the bits are now (nd_r4_plan_logic.h "0x20").
  const uint64_t np_carry = s.np_812 ? s.np_t : 0;
  s.nops41 = s.np_812 = false;
  s.np_t = 0;
  s.npw.FrameStart(np_carry);
  nd_r4_comp4_ = s.npw.Active();
  if (np_carry) ++s.np_prefix_frames;
  ++s.latch;
  // A P7 clear of an aborted frame: paid before anything reads I526 again.
  if (s.ledger.open) NdR4PayP7(command_buffer, kNdR4P7AtStart);
  NdR4State::Oracle& o = s.o;
  if (o.pending && s.latch - o.pending_latch > 8) {
    o.pending = false;
    NdLog(fmt::format("nd-r4-oracle-skip item={} f={} reason=lost", kNdR4ItemNames[o.item], o.frame));
  }
  o.building = false;
  o.armed = kNdR4ItemCount;
  s.frame = submitted_frame;
  s.stage = NdR4State::kWait;
  s.path = 0;
  s.cur = nullptr;
  s.cur_index = SIZE_MAX;
  s.ps41_index = s.ps31_index = SIZE_MAX;
  s.ps41_have = s.ps31_have = false;
  s.a_image = s.b_image = VK_NULL_HANDLE;
  s.a_tex = s.t_tex = nullptr;
  s.x6_due = s.o2_due = s.x10_due = false;
  s.live = s.dry = false;
  s.fold_frame = s.fold_wait = s.fold_armed = s.f1_late = false;
  s.shared_p5_ok = false;
  s.rn = s.rn_e1 = s.rn_e2 = s.rn_at_ps31 = s.rn_skip_ps31 = s.g0_alt_due = false;
  s.rn_s2 = s.rn_s12 = nullptr;
  s.rn_t = nullptr;
  s.ended = false;
  s.rn_c = s.rn_s = VK_NULL_HANDLE;
  s.rn_next = {};
  s.rn_next_s2 = s.rn_next_s12 = nullptr;
  const uint32_t bits = s.bits;
  if (bits != s.last_bits) {
    s.last_bits = bits;
    s.pipe_failed = false;  // (a new try after the cvar changed)
    s.shape_logged = 0;     // (the first shape refusals of the new setting are logged again)
  }
  if (!bits && !s.active) return;
  if (!s.active && bits) {
    s.active = true;
    NdLog(fmt::format("nd-r4 on bits={:#x}", bits));
  }
  if (bits) ++s.frames;
  // 0x20 without 0x1: nothing to build on (counted, one reason per frame like every 0x20 frame).
  if ((bits & kNdR4NoPs41) && !(bits & kNdR4Core)) ++s.np_reasons[kNdR4NpOff];
  // Fault injection: every N-th frame with 0x10 asked for R4 misses on purpose (latch / ps41);
  // D2's micro-oracle samples that frame (read at X, after this).
  s.force = 0;
  if (const uint32_t period = REXCVAR_GET(gta4_quest_nd_r4_force_miss);
      period && NdR4P4Wanted(bits, REXCVAR_GET(gta4_quest_nd_chain))) [[unlikely]] {
    s.force = NdR4ForceMissBits(period, REXCVAR_GET(gta4_quest_nd_r4_force_miss_mode), ++s.force_counter);
    if (s.force) {
      ++s.force_sched;
      if (s.force & kNdR4ForceNoFailsafe) g_nd_r3_plan.d2_failsafe_off_frame = submitted_frame;
      // (mode 8: no forced probe - the skipped copy and the open debt (b) are what is tested)
      if (!(s.force & kNdR4ForceNoProbe) && nd_r3_chain_ && (nd_r3_chain_frame_ & 1u))
        nd_r3_chain_->d2.sample = true;
    }
  }
  const bool planned = bits && s.plan_frame == submitted_frame && s.committed;
  s.wframe = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr);
  if (planned) {
    ++s.plan_reasons[s.reason < kNdR4ReasonCount ? s.reason : 0];
    // R4 diagnostics: the window's first refusing command; commands reaching S12 through
    // another handle (alias / address word; not refused).
    if (bits & kNdR4Rename) {
      // (s.cmds: the plan's memo, built for every command the rename scans read)
      const auto describe = [&](size_t i, const NativeCommand* c, const NdR4Touch& t) {
        const NdR4Cmd m = i < s.cmds.size() && i < s.cmd_have.size() && s.cmd_have[i] ? s.cmds[i] : NdR4Cmd{};
        const char* kind = m.kind == NdR4Kind::kDraw      ? "draw"
                           : m.kind == NdR4Kind::kClear   ? "clear"
                           : m.kind == NdR4Kind::kResolve ? "resolve"
                           : m.kind == NdR4Kind::kHandoff ? "handoff"
                                                          : "other";
        const auto idx = [](size_t k) { return k == kNdR4None ? std::string("-") : fmt::format("#{}", k); };
        return fmt::format(
            "f{} #{} {} {} by={} h={:08X} a={:08X} b={:08X} {}x{} ps={:016X} phase={} flags={:#x} "
            "(s2_first={} ps41={} ps31={} n={} s2={:08X}/{:08X} s12={:08X}/{:08X} b={:08X} {}x{})",
            submitted_frame, i, kind, t.role < kNdR4TrCount ? kNdR4TouchRoleNames[t.role] : "?",
            kNdR4RelNames[uint32_t(t.rel) & 3u], t.key.handle, t.key.address, t.key.base, t.key.width,
            t.key.height, m.ps, c ? RenderPhaseName(c->render_phase) : "-", m.flags, idx(s.plan.s2_first),
            idx(s.plan.ps41), idx(s.plan.ps31), s.plan_n, s.plan.s2.handle, s.plan.s2.address,
            s.plan.s12.handle, s.plan.s12.address, s.plan.s12.base, s.plan.s12.width, s.plan.s12.height);
      };
      if ((s.plan.rename_reason == kNdR4RnS2Early || s.plan.rename_reason == kNdR4RnS12Early) &&
          s.plan.rename_first != kNdR4None && s.rn_first_text.empty())
        s.rn_first_text = fmt::format("{}: {}", kNdR4RenameReasonNames[s.plan.rename_reason],
                                      describe(s.plan.rename_first, s.rn_first_cmd, s.plan.rename_touch));
      if (s.plan.s12_other_n) {
        ++s.rn_other_frames;
        s.rn_other_cmds += s.plan.s12_other_n;
        if (s.rn_other_text.empty())
          s.rn_other_text = describe(s.plan.s12_other_first, s.rn_other_cmd, s.plan.s12_other_touch);
      }
    }
    // X5 census.
    if (s.plan.ps41 != kNdR4None) {
      ++s.x5.planned;
      if (s.plan.reason == kNdR4Ok) {
        s.x5.swaps += s.reason != kNdR4RSwaps ? 1 : 0;
        s.x5.nop11 += s.plan.has_p11() ? 0 : 1;
      }
      s.x5.ps32 += s.plan.ps32;
      s.x5.p11_draws += s.plan.p11_draws;
      s.x5.readers_t += s.plan.readers_t;
      s.x5.readers_s12 += s.plan.readers_s12;
      s.x5.readers_s2 += s.plan.readers_s2;
      s.x5.second_r20 += s.plan.resolves_g > 1 ? 1 : 0;
    }
    if (s.wframe & 2u) ++s.x5.whole;
    if (s.wframe & 8u) ++s.x5.changed;
  }
  if (bits & kNdR4Unimplemented) ++s.c[kNdR4CUnimpl];
  const bool old_path = g_nd_r3.old_path || nd_census_frame_ || nd_stats_frame_ || nd_probe_armed_ ||
                        nd_og_frame_ || nd_ov_frame_ || nd_la_oracle_frame_ || nd_r3_oracle_frame_;
  s.dry = planned && (bits & kNdR4Dry) && s.plan.ps41 != kNdR4None;
  if (planned && (bits & kNdR4Core) && s.reason == kNdR4Ok) {
    uint32_t why = kNdR4Ok;
    if (old_path) why = kNdR4ROldPath;
    else if ((nd_r3_chain_frame_ & 4u) || NdR3DebtOpen(kNdR3DebtD) || NdR3DebtOpen(kNdR3DebtE)) why = kNdR4RD4;
    else if (s.force & kNdR4ForceLatch) why = kNdR4RForced;
    if (why != kNdR4Ok) ++s.latch_reasons[why];
    if (why == kNdR4RForced) ++s.forced;  // (an injection applied)
    s.live = why == kNdR4Ok;
  }
  if (s.live) {
    ++s.live_frames;
    // R4: F1 waits for P11's scope begin (no P11 planned: F1 after ps31 as R4).
    s.fold_frame = (bits & kNdR4Fold) && s.p11_first != nullptr && !s.pipe_failed;
    if ((bits & kNdR4Fold) && s.pipe_failed) ++s.fold_fb[kNdR4FbPipe];
    if (bits & kNdR4P4) {
      if (NdR3WantChain(kNdR3ChainD1) && nd_r3_plan_ && nd_r3_plan_->ps41 == s.ps41 && nd_r3_plan_->d1_frame) {
        nd_r4_owns_p4_ = true;
        ++s.c[kNdR4CP4Owned];
      } else {
        ++s.c[kNdR4CP4NoD1];
        ++s.latch_reasons[kNdR4RNoD1];
      }
    }
  }
  if (s.dry) ++s.dry_frames;
  // 0x20: a frame that is not live never reaches the gate at ps41 - its reason is counted here (a live
  // frame's at ps41: NdR4AtDraw).
  if ((bits & (kNdR4Core | kNdR4NoPs41)) == (kNdR4Core | kNdR4NoPs41) && !s.live)
    ++s.np_reasons[planned && s.reason == kNdR4Ok ? kNdR4NpLatch : kNdR4NpPlan];
  // R4 latch: the previous recorded frame's P7 / P12 cleared the images S2 / S12 hold now with the
  // same value; the area gate follows at E1 (this frame's eye areas).
  if (bits & kNdR4Rename) {
    const NdR4RenameHistory hist = s.rn_hist;
    s.rn_hist.valid = false;  // (consumed: only the frame right after an ended frame may use it)
    const auto alive = [&](NativeSurfaceImage* p, uint64_t life) -> NativeSurfaceImage* {
      if (!p) return nullptr;
      for (const auto& candidate : native_surface_images_)
        if (candidate.get() == p) return p->lifetime_id == life ? p : nullptr;
      return nullptr;
    };
    NativeSurfaceImage* s2 = hist.valid ? alive(s.rn_hist_s2, s.rn_hist_s2_life) : nullptr;
    NativeSurfaceImage* s12 = hist.valid ? alive(s.rn_hist_s12, s.rn_hist_s12_life) : nullptr;
    NdR4RenameLatch now;
    now.live = planned && s.live && !s.dry && !(bits & kNdR4Dry);
    now.frame = submitted_frame;
    now.s2_image = s2 ? NativeVulkanHandleIdentity(s2->resource.image) : 0;
    now.s12_image = s12 ? NativeVulkanHandleIdentity(s12->resource.image) : 0;
    // By HANDLE: the plan's R4 scans (S12 before ps41, s2_first = E1) go by the plan's handles; an
    // object of another handle sharing only the address word (Same()) would pass here while its own
    // handle went unscanned - the owner induction would not hold for it.
    now.shape_ok = s2 && s12 && s2 != s12 && s.plan.s2.handle && s.plan.s12.handle &&
                   s2->descriptor.handle == s.plan.s2.handle && s12->descriptor.handle == s.plan.s12.handle &&
                   NdR4KeyOf(s2->descriptor).Same(s.plan.s2) &&
                   NdR4KeyOf(s12->descriptor).Same(s.plan.s12) && !s2->is_reflection &&
                   !s12->is_reflection && s2->aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
                   s12->aspect == VK_IMAGE_ASPECT_COLOR_BIT && s2->format == VK_FORMAT_R8G8B8A8_UNORM &&
                   s12->format == VK_FORMAT_R8G8B8A8_UNORM && s2->samples == VK_SAMPLE_COUNT_1_BIT &&
                   s12->samples == VK_SAMPLE_COUNT_1_BIT && s2->width == s12->width &&
                   s2->height == s12->height && s2->resource.view && s12->resource.view &&
                   s.s2_first != nullptr;
    // S12's object owns no placement key now: then, using no command on its handle before ps31 (the
    // plan), it owns none until ps31 and no alias of S12 reaches its image in [E1, E2).
    now.s12_owner = NdR4OwnsPlacement(native_placement_owners_, s12);
    const uint32_t why =
        NdR4RenameLatchGate(planned ? s.plan.rename_reason : uint32_t(kNdR4RnPlan), hist, now);
    if (why != kNdR4RnOk) ++s.rn_reasons[why < kNdR4RenameReasonCount ? why : 0];  // (ok: at E1)
    if (why == kNdR4RnOk) {
      s.rn = true;
      s.rn_s2 = s2;
      s.rn_s12 = s12;
      ++s.rn_cnt[kNdR4RnCLatched];
    }
  }
  nd_r4_frame_ = uint8_t((s.live ? 1u : 0u) | (s.dry ? 2u : 0u));
  // X11: the owner of S12's key at the frame start (813 expected: P13 materialized it last).
  if (s.dry && s.ps31 && s.ps31->pipeline_state) {
    const SurfaceDescriptor& d = s.ps31->pipeline_state->render_targets[0];
    const NativePlacementOwner* owner = FindPlacementOwner(d, false);
    if (!owner || !owner->image) {
      ++s.x11_s12_none;
    } else if (owner->image->descriptor.handle == d.handle) {
      ++s.x11_s12_self;
    } else {
      ++s.x11_s12_813;  // another surface of the same EDRAM (813 in the dump frames)
      s.x11_s12_handle = owner->image->descriptor.handle;
    }
  }
  s.x_log_due = s.dry && (s.frames % kNdR4LogFrames) == 1;
  // Oracle frame (one item, rotating over the enabled and applicable ones).
  const uint32_t n = REXCVAR_GET(gta4_quest_nd_r4_oracle);
  if (n && (s.live || s.dry) && !o.failed && !o.pending && ++o.counter % n == 0) {
    uint32_t items = REXCVAR_GET(gta4_quest_nd_r4_items);
    if (!items) items = kNdR4ItemsDefault;
    uint32_t can = 0;
    // (R4 frames: ps31 is not recorded - O2 / O3 do not apply; g0 does.)
    if (s.live && s.rn) can |= (1u << kNdR4ItemO1) | (1u << kNdR4ItemO5) | (1u << kNdR4ItemG0);
    else if (s.live) can |= (1u << kNdR4ItemO1) | (1u << kNdR4ItemO2) | (1u << kNdR4ItemO3) | (1u << kNdR4ItemO5);
    else can |= (1u << kNdR4ItemO2) | (1u << kNdR4ItemX6) | ((s.wframe & 2u) ? (1u << kNdR4ItemX10) : 0u);
    can &= items;
    o.armed = o.schedule.Pick(can);  // (kNdR4ItemCount when none)
    o.alt = REXCVAR_GET(gta4_quest_nd_r4_oracle_alt);
    if (o.armed == kNdR4ItemX10) s.x10_due = s.s2_first != nullptr;
  }
}

// RecordNativeFrame scope exit: a P7 clear the frame did not pay goes to the next frame start.
void Gta4NativeGraphicsSystem::NdR4FrameExit() {
  nd_r4_frame_ = 0;
  nd_r4_owns_p4_ = false;
  nd_r4_comp4_ = false;
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
#if REX_PLATFORM_ANDROID

  if(s.m252.on) [[unlikely]] {
    auto& z=s.z247;auto& w=s.m252;
    if(z.pending&&s.path==1&&s.stage==NdR4State::kWritten){z.pending=false;z.why=21;}
    const auto& p=s.rn_next.p7;
    w.paid=p.seen&&p.recorded&&p.eye&&p.whole&&!p.dead&&
           p.image==NativeVulkanHandleIdentity(s.b_image)&&!s.ledger.open;
    const bool done=s.stage==NdR4State::kWritten&&s.frame==w.f&&s.rn_e1&&s.rn_e2;
    if(z.pending||w.inside||(z.drawn&&(s.path!=3||!done))||
       ((z.copied||z.admitted||z.drawn)&&(!done||!z.converted||s.ledger.open||
         !w.paid||w.sw!=7||w.reached!=1)))s.trip247=true;
    s.c252.Add(w,z,s.trip247,done,s.ledger.open,s.path);
    z.pending=false;w.on=false;
  }
#endif
  s.ledger.Carry();
  // 0x20: a live frame that never reached ps41 had no gate (counted here, so the reasons add up to the frames).
  if ((s.bits & (kNdR4Core | kNdR4NoPs41)) == (kNdR4Core | kNdR4NoPs41) && s.live && s.stage == NdR4State::kWait)
    ++s.np_reasons[kNdR4NpNoPs41];
  // R4: a frame that stopped without E2 (aborted before ps31, or E2 impossible at ps31) restores the
  // old path's roles before FinalizePlannedResolveSwaps runs the remaining swaps (in plan order): E1
  // conjugated by the swaps executed since (nd_r4_plan_logic.h NdR4RenameExitAction - 812 may have
  // executed without 274). The frame's picture is not exact (counted lost).
  if (s.rn_e1 && !s.rn_e2) {
    const auto executed = [&](const NativeCommand* c) {
      if (!c || c->resolve_swap >= planned_resolve_swaps_.size()) return false;
      const PlannedResolveSwap& p = planned_resolve_swaps_[c->resolve_swap];
      return p.command == c && p.executed;
    };
    const bool swapped274 = executed(s.r274), swapped812 = executed(s.r812);
    const uint32_t act = NdR4RenameExitAction(true, false, swapped274, swapped812);
    NativeTextureImage* t = s.rn_t;  // (E1 checked: both planned swaps trade with this texture)
    if (act == kNdR4RnExitE2 && t) {
      NdR4ExchangeSurfaceTexture(*s.rn_s12, *t);
      MarkNativeSurfaceImageUsed(*s.rn_s12);
      StageNativeTextureFlightResources(*t);
      ++s.rn_cnt[kNdR4RnCExitE2];
    } else if (act == kNdR4RnExitS2T && t) {
      NdR4ExchangeSurfaceTexture(*s.rn_s2, *t);
      MarkNativeSurfaceImageUsed(*s.rn_s2);
      StageNativeTextureFlightResources(*t);
      ++s.rn_cnt[kNdR4RnCExitS2T];
    } else {
      NdR4ExchangeSurfaces(*s.rn_s2, *s.rn_s12);
      ++s.rn_cnt[kNdR4RnCExitUndo];
    }
    s.rn_e2 = true;
    ++s.rn_cnt[kNdR4RnCLost];
    s.rn_hist.valid = false;
    NdLog(fmt::format("nd-r4: rename stopped before E2 f={} 274={} 812={} exit={} (frame not exact)", s.frame,
                      swapped274 ? 1 : 0, swapped812 ? 1 : 0,
                      act == kNdR4RnExitE2 ? "s12_t" : act == kNdR4RnExitS2T ? "s2_t" : "undo_e1"));
  }
  // R3 D2 at VRS 4: a frame that did not reach NdR4EndFrame did not show R4 owning P4.
  if (!s.ended) s.p4_trust.Frame(false);
  if (s.o.building) {
    s.o.building = false;
    NdLog(fmt::format("nd-r4-oracle-skip item={} f={} reason=frame-exit", kNdR4ItemNames[s.o.item], s.frame));
  }
}

// After the record loop, outside scopes.
void Gta4NativeGraphicsSystem::NdR4EndFrame(VkCommandBuffer command_buffer) {
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
  // 0x20: ps41 is not owed. A frame without 812 never started the watch (T did not get the stipple .a
  // either: 812's swap is what moves it there) - counted no812.
  if (s.nops41 && s.stage == NdR4State::kSkipped) {
    s.stage = NdR4State::kWritten;
    s.path = 4;
  }
  if (s.nops41 && !s.np_812) ++s.np_no812;
  if(s.cx_applied){
    if(s.nops41 && s.np_812 && s.stage==NdR4State::kWritten && !s.np_comp_miss && !s.np_prefix_miss)++s.cx.completed;
    else s.cxstop=true;
  }
  if(s.cx.mode && (s.np_comp_miss || s.np_prefix_miss))s.cxstop=true;
  if (s.live && s.stage == NdR4State::kSkipped) {
    ++s.c[kNdR4CLost];
    NdLog(fmt::format("nd-r4: ps41 skipped but never written f={} (ps31 seen {})", s.frame,
                      s.ps31_index != SIZE_MAX ? 1 : 0));
    s.stage = NdR4State::kRefused;
  }
  if (s.ledger.open) NdR4PayP7(command_buffer, kNdR4P7AtEnd);
  if (s.o.building && s.o.item == kNdR4ItemG0 && s.o.parts < 2) {
    // (g0 alt 5 whose second read never came: one part would read as "0 differences".)
    s.o.building = false;
    NdLog(fmt::format("nd-r4-oracle-skip item=g0 f={} reason=alt5-unfinished", s.frame));
  }
  if (s.o.building) NdR4OracleCommit(command_buffer);
  // R3 D2 at VRS 4: the trust the next prepares give D1's dropped writes (NdR4PredictsP4).
  s.p4_trust.Frame(nd_r4_owns_p4_ && s.stage == NdR4State::kWritten);
  s.ended = true;
  // R4: this frame's P7 / P12 facts are the next frame's history (only a live frame that paid P7
  // at P12 and saw P12; an E1 without E2 here is handled - and counted - at the frame exit).
  s.rn_hist = {};
  if ((s.bits & kNdR4Rename) && s.live && s.rn_next.p7.seen && s.rn_next.p12.seen && s.rn_next_s2 &&
      s.rn_next_s12 && (!s.rn_e1 || s.rn_e2)) {
    s.rn_hist = s.rn_next;
    s.rn_hist.valid = true;
    s.rn_hist.tail_dirty = s.plan.rename_tail_dirty;  // (writes of C / S after 812)
    s.rn_hist.frame = s.frame;
    s.rn_hist_s2 = s.rn_next_s2;
    s.rn_hist_s12 = s.rn_next_s12;
    s.rn_hist_s2_life = s.rn_next_s2->lifetime_id;
    s.rn_hist_s12_life = s.rn_next_s12->lifetime_id;
  }
  if (s.active && s.frames >= kNdR4LogFrames) NdR4Log(false);
  if (s.active && !s.bits) {
    NdR4Log(true);
    s.active = false;
  }
}

void Gta4NativeGraphicsSystem::NdR4Log(bool final_flush) {
  NdR4State& s = *nd_r4_;
  if (!s.frames) return;
  const auto list = [](const auto& v, const char* const* names, size_t count) {
    std::string out;
    for (size_t i = 0; i < count; ++i) {
      if (!v[i]) continue;
      out += fmt::format("{}{}:{}", out.empty() ? "" : ",", names[i], v[i]);
    }
    return out.empty() ? std::string("-") : out;
  };
  const NdR4P7Ledger& l = s.ledger;
  // 0x20 (own line nd-r4/nops41, only while the bit is set or something was counted): skip_live = live:,
  // refusals by reason (one reason per 0x20 frame: live + the gate counts = the frames with 0x20).
  std::string np;
  uint64_t np_any = s.np_comp4 + s.np_comp_miss + s.np_comp_other + s.np_prefix_frames + s.np_no812;
  for (const uint64_t v : s.np_reasons) np_any += v;
  if ((s.bits & kNdR4NoPs41) || np_any) {
    std::array<uint64_t, kNdR4NpReasonCount> gate = s.np_reasons;
    gate[kNdR4NpOk] = 0;
    np = fmt::format("nd-r4/nops41: n={} bits={:#x} nops41=live:{},comp4:{},comp_miss:{},prefix_miss:{},"
                     "comp_other:{},prefix_frames:{},no812:{},prefix_scans:{} nops41_gate={} first=[{}]",
                     s.frames, s.bits, s.np_reasons[kNdR4NpOk], s.np_comp4, s.np_comp_miss, s.np_prefix_miss,
                     s.np_comp_other, s.np_prefix_frames, s.np_no812, s.np_prefix_scans,
                     list(gate, kNdR4NpReasonNames, kNdR4NpReasonCount),
                     s.np_first.empty() ? std::string("-") : s.np_first);
  }
  NdLog(fmt::format("nd-r4/plan: n={} bits={:#x} live={} dry={} plan={} latch={} rec={} {} fold_fb={} "
                    "fold_shape={} p7=p12:{},late:{},carried:{},restack:{},dead:{},lost:{}{}",
                    s.frames, s.bits, s.live_frames, s.dry_frames,
                    list(s.plan_reasons, kNdR4ReasonNames, kNdR4ReasonCount),
                    list(s.latch_reasons, kNdR4ReasonNames, kNdR4ReasonCount),
                    list(s.rec, kNdR4RecNames, kNdR4RecCount), list(s.c, kNdR4CNames, kNdR4CCount),
                    list(s.fold_fb, kNdR4FbNames, kNdR4FbCount),
                    list(s.fold_shape, kNdR4ShapeNames, kNdR4ShCount), l.paid[kNdR4P7AtP12] - s.p7_paid_seen[kNdR4P7AtP12],
                    l.paid[kNdR4P7AtEnd] - s.p7_paid_seen[kNdR4P7AtEnd],
                    l.paid[kNdR4P7AtStart] - s.p7_paid_seen[kNdR4P7AtStart],
                    l.paid[kNdR4P7AtDefer] - s.p7_paid_seen[kNdR4P7AtDefer],
                    l.dead_skips - s.p7_dead_seen, l.lost - s.p7_lost_seen,
                    final_flush ? " (off)" : ""));
  if (!np.empty()) NdLog(np);
  {
    auto& x=s.cx;
    NdLog(fmt::format("CX12 mode={} f={} n={} retry={} read={} v6={} v3={} pass={} applied={} done={} watch={} "
                     "decline={} key={} bin={} override={} mask={} alias={} stages={} badwatch={} fake={} miss={} prefix={} "
                     "stop={}",x.mode,x.frames,s.frames,x.retry,x.read,x.v6,x.v3,x.accept,x.applied,x.completed,x.watch,
                     x.decline,x.why[cx12::Key],x.why[cx12::Binary],x.why[cx12::Override],x.why[cx12::Mask],
                     x.why[cx12::Alias],x.why[cx12::Stages],x.why[cx12::Watch],x.why[cx12::Fake],
                     s.np_comp_miss,s.np_prefix_miss,s.cxstop?1:0));
    const auto& p=s.pk;
    if(x.mode) NdLog(fmt::format("CXPAGE mode={} f={} logical_ps14={} tries={} pass={} slots={} ps14={} first={}",
                          x.mode,x.frames,p.lights14,p.page_tries,p.page_ok,p.page_slots,p.page_ps14,p.page_why));
    if(x.mode) NdLog(fmt::format("CXPK mode={} f={} tries={} pass={} refused={} plain={} carriers={} members={} expected={} "
                     "slots={} hi={} null={} ps31={} light={} ps12={} comp={} first={} win={} idx={} sub={} slot={} at={}",
                     x.mode,x.frames,p.tries,p.pass,p.refused,p.draws,p.carriers,p.members,p.expected,p.slots,p.high,p.empty,
                     p.copy,p.lights,p.cp,p.comp,p.first,p.win,p.idx,p.sub,p.slot,p.at));
    s.pk={};
    uint32_t mode=x.mode;bool debug=x.debug;x={};x.mode=mode;x.debug=debug;
  }
  s.np_reasons = {};
  s.np_comp4 = s.np_comp_miss = s.np_comp_other = s.np_prefix_scans = 0;
  s.np_prefix_frames = s.np_prefix_miss = s.np_no812 = 0;
  s.np_first.clear();
  if ((s.bits & kNdR4Rename) || s.rn_cnt[kNdR4RnCLatched])
    NdLog(fmt::format("nd-r4/rename: n={} gate={} {} first=[{}] s12_other=frames:{},cmds:{} [{}]", s.frames,
                      list(s.rn_reasons, kNdR4RenameReasonNames, kNdR4RenameReasonCount),
                      list(s.rn_cnt, kNdR4RnCNames, kNdR4RnCCount),
                      s.rn_first_text.empty() ? std::string("-") : s.rn_first_text, s.rn_other_frames,
                      s.rn_other_cmds, s.rn_other_text.empty() ? std::string("-") : s.rn_other_text));
  if (s.bits & kNdR4P4)
    NdLog(fmt::format("nd-r4/p4: owned={} no_d1={} trust_streak={} predicts={} forced={} sched={} "
                      "(R3 D2 at VRS >= 2x2; D2 trusts on the cvars, misses: nd-r3/d2v4)",
                      s.c[kNdR4CP4Owned], s.c[kNdR4CP4NoD1], s.p4_trust.streak,
                      NdR4PredictsP4() ? 1 : 0, s.forced, s.force_sched));
  s.forced = s.force_sched = 0;
  // gta4_quest_nd_r4_plan_ref 2 (plan_bad / cmd_bad must stay 0).
  if (s.ref_frames) {
    NdLog(fmt::format("nd-r4/ref: n={} checked={} plan_bad={} cmd_bad={} cmds={} first=[{}]", s.frames,
                      s.ref_frames, s.ref_plan_bad, s.ref_cmd_bad, s.ref_cmds_cmp,
                      s.ref_first.empty() ? std::string("-") : s.ref_first));
    s.ref_frames = s.ref_plan_bad = s.ref_cmd_bad = s.ref_cmds_cmp = 0;
    s.ref_first.clear();
  }
  if (s.dry_frames) {
    const NdR4State::X5& x = s.x5;
    NdLog(fmt::format("nd-r4x/plan: n={} planned={} swaps3={} nop11={} ps32={} p11_draws={} "
                      "readers_t={} readers_s12={} readers_s2={} second_r20={} whole={} changed={}",
                      s.frames, x.planned, x.swaps, x.nop11, x.ps32, x.p11_draws, x.readers_t,
                      x.readers_s12, x.readers_s2, x.second_r20, x.whole, x.changed));
    NdLog(fmt::format("nd-r4x/sampler: ps41 {} ps31 {} comp {}", s.x1_ps41.empty() ? "-" : s.x1_ps41,
                      s.x1_ps31.empty() ? "-" : s.x1_ps31, s.x1_comp.empty() ? "-" : s.x1_comp));
    const bool eq = s.x3_seen[1] && s.x3_seen[2] && s.x3_raw[1] == s.x3_raw[2];
    NdLog(fmt::format("nd-r4x/clear: r768={} [{}] r274={} [{}] r812={} [{}] v7_eq_v12={}",
                      s.x3_seen[0] ? s.x3_bits[0] : "-", s.x3_area[0], s.x3_seen[1] ? s.x3_bits[1] : "-",
                      s.x3_area[1], s.x3_seen[2] ? s.x3_bits[2] : "-", s.x3_area[2], eq ? 1 : 0));
    NdLog(fmt::format("nd-r4x/place: s12_owner_start=alias:{},self:{},none:{} (alias {:08X}) "
                      "rt2_owner_274=s2:{},other:{} ready(slow/fast) r768={}/{} r274={}/{} r812={}/{} "
                      "mat812_seen={}",
                      s.x11_s12_813, s.x11_s12_self, s.x11_s12_none, s.x11_s12_handle,
                      s.x11_rt2_s2, s.x11_rt2_other, s.x11_ready[0][0], s.x11_ready[0][1],
                      s.x11_ready[1][0], s.x11_ready[1][1], s.x11_ready[2][0], s.x11_ready[2][1],
                      s.x11_mat812));
  }
  s.frames = s.live_frames = s.dry_frames = 0;
  s.plan_reasons = {};
  s.latch_reasons = {};
  s.rec = {};
  s.c = {};
  s.fold_fb = {};
  s.fold_shape = {};
  s.rn_reasons = {};
  s.rn_cnt = {};
  s.rn_first_text.clear();
  s.rn_other_text.clear();
  s.rn_other_frames = s.rn_other_cmds = 0;
  s.p7_paid_seen = l.paid;
  s.p7_dead_seen = l.dead_skips;
  s.p7_lost_seen = l.lost;
  s.x5 = {};
  s.x3_seen = {};
  s.x1_ps41.clear();
  s.x1_ps31.clear();
  s.x1_comp.clear();
  s.x11_s12_813 = s.x11_s12_self = s.x11_s12_none = 0;
  s.x11_rt2_s2 = s.x11_rt2_other = s.x11_mat812 = 0;
  s.x11_ready = {};
}

// ---------------------------------------------------------------- per command --
bool Gta4NativeGraphicsSystem::NdR4Due(const NativeCommand* command, size_t command_index) {
  NdR4State& s = *nd_r4_;
  s.cur = command;
  s.cur_index = command_index;
  // R4: E1 before the first command attaching S2, E2 before ps31 (scopes ended by the caller).
  // (S2: the verdict's terms are nd_due_pure.h NdR4DueTerms -- the same expressions, factored, so the head-time
  // proof's NdR4DuePure is this verdict without the two writes above; host-pinned.)
  return NdR4DueTerms(s, command, command_index, uint32_t(kNdR4ItemO1));
}

// NdR4Due's verdict without its writes of s.cur / s.cur_index (the R4 hooks read them): a G native's proof at its
// run head asks about its carrier's index.
bool Gta4NativeGraphicsSystem::NdR4DuePure(const NativeCommand* command, size_t command_index) const {
  return NdR4DueTerms(*nd_r4_, command, command_index, uint32_t(kNdR4ItemO1));
}

// The caller ended any scope.
void Gta4NativeGraphicsSystem::NdR4BeforeCommand(VkCommandBuffer command_buffer,
                                                 const NativeCommand* command, size_t command_index) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  if (s.rn && !s.rn_e1 && command == s.s2_first) NdR4RenameE1(command_buffer);
  if (s.rn_e1 && !s.rn_e2 && command == s.ps31) NdR4RenameE2(command_buffer, *command);
  if (s.g0_alt_due && command_index > s.ps41_index) {
    // g0 alt 4 (negative control): S (in S2, RT2 written) against C (in S12, its start content).
    // g0 alt 5 (positive control): part 1 = C after the G-buffer (S12 holds it until E2).
    s.g0_alt_due = false;
    if (o.armed == kNdR4ItemG0 && o.alt == 5) {
      if (o.building && o.item == kNdR4ItemG0 && s.rn_e1 && !s.rn_e2 && s.rn_s12 &&
          s.rn_s12->resource.image == s.rn_c) {
        NdR4OracleCopy(command_buffer, s.rn_s12->resource.image, s.rn_s12->layout);
        NdR4OracleCommit(command_buffer);
      } else if (o.building && o.item == kNdR4ItemG0) {
        o.building = false;
        NdLog(fmt::format("nd-r4-oracle-skip item=g0 f={} reason=alt5-c-moved", s.frame));
      }
    } else if (o.armed == kNdR4ItemG0 && s.rn_e1 && s.rn_s2 && s.rn_s12 &&
        NdR4OracleBegin(kNdR4ItemG0, s.rn_s2->width, s.rn_s2->height, NdR4AreasOf(s.rn_treat).get(),
                        s.rn_treat.foveated)) {
      NdR4OracleCopy(command_buffer, s.rn_s2->resource.image, s.rn_s2->layout);
      NdR4OracleCopy(command_buffer, s.rn_s12->resource.image, s.rn_s12->layout);
      o.note = "alt=4 at=after_gbuffer";
      NdR4OracleCommit(command_buffer);
    }
  }
  if (s.x10_due && command == s.s2_first) {
    s.x10_due = false;
    NdR4X10Seed(command_buffer, *command);
  }
  if (s.x6_due && command_index > s.ps41_index) {
    s.x6_due = false;
    if (o.armed == kNdR4ItemX6 && s.ps41_have) {
      NativeSurfaceImage* c = s.ps41_target.color_surfaces[2];
      if (c && NdR4OracleBegin(kNdR4ItemX6, c->width, c->height, NdR4AreasOf(s.p5).get(), s.p5.foveated)) {
        NdR4OracleCopy(command_buffer, c->resource.image, c->layout);
        o.note = "path=old";
        NdR4OracleCommit(command_buffer);
      }
    }
  }
  if (s.ps31_index == SIZE_MAX || command_index <= s.ps31_index) return;
  // After P10 (ps31 recorded): O2 / O3 samples, then F1, then O1's readback.
  NativeSurfaceImage* s12 = s.ps31_have ? s.ps31_target.color_surfaces[0] : nullptr;
  if (s.o2_due) {
    s.o2_due = false;
    NativeTextureImage* t = s.t_tex;
    if (!t && s.ps31 && s.ps31->textures[0]) {
      const auto it = native_texture_images_.find(s.ps31->textures[0]->generation);
      t = it != native_texture_images_.end() ? it->second.get() : nullptr;
    }
    if (o.armed == kNdR4ItemO2 && s12 && t && t->resource.image &&
        NdR4OracleBegin(kNdR4ItemO2, s12->width, s12->height, NdR4AreasOf(s.p10).get(), s.p10.foveated)) {
      NdR4OracleCopy(command_buffer, s12->resource.image, s12->layout);
      NdR4OracleCopy(command_buffer, t->resource.image, t->layout);
      o.note = s.live ? "path=r40" : "path=old";
      NdR4OracleCommit(command_buffer);
    }
    if (o.armed == kNdR4ItemO3 && s.live && s12) NdR4O3(command_buffer, *s12);
  }
  // F1 (F0 frames wrote C at 274: S12 holds the code since P10 copied it). R4: a fold frame
  // leaves it to the next scope begin (P11: NdR4AtScopeBegin folds ps41' or records F1 there).
  // (0x20: nothing is owed - ps41 is not recorded at all.)
  bool f1 = s.live && s.stage == NdR4State::kSkipped && !s.fold_wait && !s.f1_late && !s.nops41;
  if (f1 && s.fold_frame) {
    s.fold_wait = true;
    f1 = false;
  }
#if REX_PLATFORM_ANDROID
  const bool meter252=s.m252.on&&f1;
  const uint64_t f252=meter252?cx252::Ns():0;
  if(meter252&&(!s.z247.mode||s.z247.mode==2))++s.z247.asked;
  if(s.z247.mode && s.z247.mode!=2 && f1) [[unlikely]] {

    auto& z=s.z247;
    ++z.asked;
    const auto guard247=[&]()->uint32_t{
      const auto& w=s.m252;
      if(!w.on||w.f!=s.frame||!w.valid||!w.main||!w.ready||!w.pub||w.err||
         w.sw!=3||!w.T||!w.s2||w.inside||w.slot!=active_frame_slot_||
         !submission_tracker_||w.sub!=submission_tracker_->GetCurrentSubmission())return 16;
      if(z.asked!=1||z.f!=s.frame||s.frame!=s.plan_frame||s.bits!=0x35u||s.fold_frame||s.nops41||
         s.cx_plan||s.cx_applied||s.cxstop||s.force||s.cx.mode||!s.live||!s.p11_first||
         !s.ps31_have||command_index!=s.ps31_index+1||s.stage!=NdR4State::kSkipped||
         !s.device||s.f1_late||s.fold_wait||s.o.pending||s.o.armed!=kNdR4ItemCount||s.o.building||
         s.reason!=kNdR4Ok||s.rn||!s.rn_e1||!s.rn_e2||s.rn_skip_ps31||s.rn_at_ps31)return 1;
      if(z.p2!=1||z.pre||(!z.copied&&z.mode==3)||!z.converted||!s.ledger.open)return 2;
      if(!cx247::Whole(s.p5)||!cx247::Whole(s.p7.treat)||!cx247::Whole(s.rn_treat))return 3;
      if(!s.ps41_have||!s.ps41||!s.ps41->pipeline_state||!s.ps41->shader_state||!s.ps41->bindings_prepared||
         s.ps41->temporal_composite_mode||s.ps41->split_postfx_applied||
         s.ps41->temporal_scene_binding||s.ps41_target.temporal_shader||nd_geom_live_)return 4;
      if(!s12||s12!=s.rn_s12||s12->resource.image!=s.rn_s||s12->resource.image==s.a_image||
         s12->resource.image==s.b_image||s12->format!=VK_FORMAT_R8G8B8A8_UNORM||
         s12->width!=1440u||s12->height!=1488u||s12->samples!=VK_SAMPLE_COUNT_1_BIT||
         s12->layout!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||
         s.ps41_target.color_attachment_mask!=4u||NativeColorWriteMaskForTarget(s.ps41_target.color_write_mask,2)!=8u||
         !s.ps41_target.color_surfaces[2]||s.ps41_target.color_formats[2]!=s12->format||
         s.ps41_target.samples!=s12->samples||s.ps41_target.width!=1440u||s.ps41_target.height!=1488u)return 5;
      if(!s.a_tex||!s.t_tex||!s.rn_s2||s.rn_s2!=s.p7.surface||s.p7.image!=s.b_image||
         s.rn_s2->resource.image!=s.b_image||s.rn_s2->resource.view!=s.p7.view||
         s.a_tex->resource.image!=s.a_image||s.a_image!=z.a||s.b_image!=z.b||
         s.a_tex->resource.view!=z.av||s.p7.view!=z.bv||
         s.a_tex->resource.memory!=z.am||s.rn_s2->resource.memory!=z.bm||
         s12->resource.memory==z.am||s12->resource.memory==z.bm||!s12->resource.memory||
         s.a_tex->layout!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||
         s.rn_s2->layout!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||
         !s.a_tex->source||s.a_tex->source->generation!=z.ga||s.a_tex->descriptor_lifetime!=z.la||
         s.rn_s2->swap_descriptor_lifetime!=z.lb||s.plan.a!=z.ga||s.plan.t!=z.gb)return 6;
      const auto& cmd=*s.ps41;
      const auto& pp=*cmd.pipeline_state;
      const auto* vs=pp.vertex_shader_resource;const auto* ps=pp.pixel_shader_resource;
      if(!vs||!ps||vs->hash!=0x2299F2D447D96CC6ull||ps->hash!=0xA11692B372C58D98ull||
         vs->module_code_hashes[0]!=0x410886107EB6F9ABull||vs->module_code_hashes[1]||
         vs->module_code_hashes[2]||vs->module_code_hashes[3]||
         ps->module_code_hashes[0]!=0x284C2AF7100D7D4Bull||ps->module_code_hashes[1]!=0x6B3DE3AAAFF3DDA3ull||
         ps->module_code_hashes[2]||ps->module_code_hashes[3]||vs->used_texture_mask||
         vs->override_used_texture_mask||ps->used_texture_mask!=3u||ps->override_used_texture_mask||
         vs->override_early_module||vs->override_late_module||ps->override_early_module||ps->override_late_module)return 7;
      if(cmd.descriptor_page>=native_descriptor_pages_.size()||active_frame_slot_>=native_descriptor_working_sets_.size()||
         cmd.used_texture_mask!=3u||cmd.descriptor_copy!=active_descriptor_copy_||
         cmd.descriptor_page%NativeFrameContextRing::kSlotCount!=active_frame_slot_)return 8;
      const auto& page=native_descriptor_pages_[cmd.descriptor_page];
      const auto ep=native_descriptor_working_sets_[active_frame_slot_].epoch();
      if(cmd.image_descriptor_epoch!=ep||cmd.sampler_descriptor_epoch!=ep||page.frame_epoch!=ep||
         page.images_dirty||page.samplers_dirty||!page.descriptor_sets[0])return 9;
      const auto slot=[&](uint32_t j,VkImageView view,uint64_t life,uint64_t gen){
        if(j>=cmd.textures.size()||!cmd.textures[j]||cmd.textures[j]->generation!=gen||
           cmd.textures[j]->packed_depth_source||j>=cmd.texture_descriptor_indices.size()||
           j>=cmd.sampler_descriptor_indices.size())return false;
        const uint32_t ii=cmd.texture_descriptor_indices[j],si=cmd.sampler_descriptor_indices[j],mask=1u<<j;
        if(!ii||!si||ii>=page.published_image_count||ii>=page.published_images.size()||ii>=page.image_slots.size()||
           si>=page.published_sampler_count||si>=page.published_samplers.size()||si>=page.sampler_slots.size()||
           !(page.published_images[ii]==page.image_slots[ii])||!(page.published_samplers[si]==page.sampler_slots[si]))return false;
        return page.image_slots[ii].generation==life&&page.image_slots[ii].views[0]==view&&
               page.sampler_slots[si].generation&&page.sampler_slots[si].sampler&&
               (cmd.realized_image_mask&mask)&&(cmd.realized_sampler_mask&mask)&&
               !((cmd.failed_texture_mask|cmd.guest_null_texture_mask)&mask);
      };
      if(!slot(0,z.av,z.la,z.ga)||!slot(1,z.bv,z.lb,z.gb))return 10;
      const auto sa=cmd.sampler_descriptor_indices[0],sb=cmd.sampler_descriptor_indices[1];
      VkSampler sampler=page.sampler_slots[sa].sampler;
      if(sampler!=page.sampler_slots[sb].sampler||QuestCompositeFilterPinned()!=1u)return 11;
      auto& bytes=s.shared_p5;
      if(!NdR4SharedBytes(cmd,s.ps41_target,false,bytes.data()))return 12;
      auto val=[&](size_t at){ uint32_t n;std::memcpy(&n,bytes.data()+at,4);return n; };
      static_assert(sizeof(NativeSharedConstants)>=1008);
      if(val(0)!=cmd.texture_descriptor_indices[0]||val(4)!=cmd.texture_descriptor_indices[1]||
         val(416)!=sa||val(420)!=sb||val(752)!=val(756)||(val(752)&0x7fffffffu)>=0x7f800000u||
         val(972)!=0x3f800000u||val(988)!=0||val(1004)!=0x3f800000u)return 13;
      {
        const auto& ff=cmd.fixed_function_state;
        const auto& t=s.ps41_target;
        const auto& sc=ff.scissor;
        const auto& vp=ff.viewport_bits;
        uint32_t why=0;
        DrawPrimitiveUpCommand draw{};
        const bool up=cmd.type==CommandType::kDrawPrimitiveUp && cmd.bytes.size()>=sizeof(draw);
        if (up) std::memcpy(&draw,cmd.bytes.data(),sizeof(draw));
        const auto* vd=cmd.pipeline_state->vertex_declaration_resource.get();
        const auto mask=SelectNativePipelineSampleMask(ff.sample_mask,uint32_t(t.guest_samples),uint32_t(t.samples));
        if (!mask.representable || !(mask.host_mask&1u)) why|=1;
        if (!up || draw.primitive_type!=uint32_t(xenos::PrimitiveType::kRectangleList) ||
            draw.vertex_count!=3 || draw.stride<8 || (draw.stride&3u) || draw.stride>128 ||
            size_t(draw.stride)*3!=cmd.payload.size() || draw.vertex_data_size!=cmd.payload.size()) why|=2;
        if (ff.cull_mode || ff.polygon_mode!=uint32_t(NativePolygonMode::kFill) ||
            ff.user_clip_plane_enable_mask || ff.alpha_test_enable || ff.alpha_to_mask_enable ||
            ff.depth_bias_enable || !NdR3D1aNoDepthStencilEffect(NdR3StateOf(ff))) why|=4;
        if (!t.logical_width || !t.logical_height || t.logical_width>16384 || t.logical_height>16384 ||
            sc[0]>0 || sc[1]>0 || sc[2]<int32_t(t.logical_width) || sc[3]<int32_t(t.logical_height)) why|=8;
        const auto bits=[](uint32_t n){return std::bit_cast<float>(n);};
        const auto viewport=SelectNativeViewport(
          {bits(vp[0]),bits(vp[1]),bits(vp[2]),bits(vp[3]),bits(vp[4]),bits(vp[5])},
          t.logical_width?float(t.width)/float(t.logical_width):1.f,
          t.logical_height?float(t.height)/float(t.logical_height):1.f,t.width,t.height,s.device->properties());
        const VkViewport& v=viewport.viewport;
        if (viewport.empty || v.x!=0 || v.y!=0 || v.width!=1440.f || v.height!=1488.f) why|=16;
        if (n5_l_rec_==&cmd || nd_r7_draw_==&cmd || g_m30sh_scissor_cmd==&cmd ||
            n1_f2_band_draw_==&cmd || REXCVAR_GET(gta4_native_debug_gpu_attribution)==1 ||
            g_quest_debug_draw.drop_active) why|=32;
        static_assert(offsetof(NativeSharedConstants,half_pixel_offset_x)==552 &&
                      offsetof(NativeSharedConstants,half_pixel_offset_y)==556);
        const auto dx=bits(val(552)), dy=bits(val(556));
        if (!t.logical_width || !t.logical_height || val(576)!=0 ||
            dx!=1.f/float(t.logical_width) || dy!=-1.f/float(t.logical_height)) why|=64;
        // Hash explicit scalars, declaration and payload only. No pointer, handle, frame or padding.
        uint64_t h=14695981039346656037ull;
        auto add=[&](uint32_t n) { for (unsigned q=0;q<4;++q) h=(h^((n>>(q*8))&255u))*1099511628211ull; };
        add(uint32_t(cmd.type));add(draw.primitive_type);add(draw.vertex_count);add(draw.stride);
        add(draw.vertex_data_size);add(t.logical_width);add(t.logical_height);
        add(ff.cull_mode);add(ff.polygon_mode);add(ff.sample_mask);add(mask.host_mask);
        for(auto n:sc)add(uint32_t(n));
        for(auto n:vp)add(n);
        add(val(532));add(val(552));add(val(556));
        uint32_t pos=~0u,uv=~0u,pt=0,ut=0,np=0,nu=0;
        // Captured PS41 declaration, XXH3 with seed 0, cross-checked with four explicit slots.
        // The packed colour is a single 4-byte word. It must never be parsed as float data.
        static_assert(sizeof(VertexElement)==12);
        if (!vd || vd->maximum_stream || vd->elements.size()!=4 ||
            vd->content_hash!=0xD81C4FF8916D98CAull || draw.stride!=36u) why|=128;
        if (vd && vd->elements.size()<=16) {
          add(uint32_t(vd->elements.size()));
          uint32_t i=0;
          for (const auto& e:vd->elements) {
            add(e.stream);add(e.offset);add(e.type);add(e.method);add(e.usage);add(e.usage_index);
            const auto loc=ConvertVertexUsageToLocation(e.usage,e.usage_index);
            if (loc==0) { pos=e.offset;pt=e.type;++np; }
            if (loc==13) { uv=e.offset;ut=e.type;++nu; }
            constexpr uint32_t offsets[]={0,12,24,28},types[]={0x2A23B9,0x2A23B9,0x182886,0x2C23A5},
                               usages[]={0,3,10,5},locations[]={0,4,17,13},sizes[]={12,12,4,8};
            if (i>=4 || e.stream || e.method || e.usage_index || e.padding ||
                e.offset!=offsets[i] || e.type!=types[i] || e.usage!=usages[i] ||
                loc!=locations[i] || uint32_t(e.offset)+sizes[i]>draw.stride) why|=128;
            ++i;
          }
          if(np!=1 || nu!=1 || pos!=0 || uv!=28 || pt!=0x2A23B9 || ut!=0x2C23A5) why|=128;
        }
        if (cmd.payload.size()<=384) for (uint8_t b:cmd.payload) h=(h^b)*1099511628211ull;
        else why|=2;
        z.hash=h;
        // RecordPrimitiveUp expands three corners to a fourth. VS20 reads location 0.xy
        // as 2*pos-1, adds the logical half pixel, then negates y. Verify a finite
        // nondegenerate axis-aligned rectangle with 3 distinct corners.
        float p[3][4]{},loX=0,loY=0,hiX=0,hiY=0;
        if (!(why&(2u|128u))) {
          for (unsigned i=0;i<3;++i) {
            for(unsigned j=0;j<4;++j) {
              uint32_t a;
              const size_t off=size_t(i)*draw.stride+(j<2?pos:uv)+(j&1u)*4u;
              std::memcpy(&a,cmd.payload.data()+off,4);
              a=__builtin_bswap32(a);
              const uint32_t ab=a&0x7fffffffu;
              if ((ab && ab<0x00800000u) || ab>0x40800000u) {why|=256;continue;}
              p[i][j]=bits(a);
            }
          }
          float minx=p[0][0],maxx=minx,miny=p[0][1],maxy=miny;
          for (unsigned i=1;i<3;++i) {
            minx=std::min(minx,p[i][0]);maxx=std::max(maxx,p[i][0]);
            miny=std::min(miny,p[i][1]);maxy=std::max(maxy,p[i][1]);
          }
          uint32_t corner=0;
          for (unsigned i=0;i<3;++i) {
            const float a=p[i][0],b=p[i][1];
            if ((a!=minx && a!=maxx) || (b!=miny && b!=maxy)) why|=256;
            const uint32_t bit=1u<<((a==maxx?1:0)+(b==maxy?2:0));
            if (corner&bit) why|=256;
            corner|=bit;
          }
          loX=(minx+dx*.5f)*1440.f;hiX=(maxx+dx*.5f)*1440.f;
          loY=(1.f-maxy-dy*.5f)*1488.f;hiY=(1.f-miny-dy*.5f)*1488.f;
          // Equal-to-centre left/top cases require matched both-eye O1 before pinning the hash.
          if (!(loX<=.5f && hiX>1439.5f && loY<=.5f && hiY>1487.5f)) why|=512;
        }
        if (h!=0x646f762d5e62db51ull) why|=1024;
        z.geom=why;

        if(why)return 14;
      }
      const uint32_t rc=Cx477PairV1(z.mode,w.f,w.slot,w.sub,&z.ticket477,command_buffer,z.b,z.bv,z.bm,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        z.a,z.av,z.am,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,page.descriptor_sets[0],val(0),val(4),sa,sb,sampler,2);
      if(rc)return 40+rc;
      if(!s.p11z.Prepare(s.device)||!s.p11z.Ready(s.device))return 15;
      return 0;
    };
    z.why=guard247();
    if(meter252)s.m252.dh+=cx252::Ns()-f252;

    if(!z.why&&(z.mode==3||z.mode==4||z.mode==8)){
      const auto sync=ImageLayoutSynchronization(s12->layout,s12->aspect);
      NdLaBarrier(s.device->functions(),command_buffer,s12->resource.image,VK_IMAGE_ASPECT_COLOR_BIT,
        s12->layout,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,sync.stages,sync.access,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,kNdLaColourAccess);
      s12->layout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      quest_stereo::NoteSampledViews(command_buffer,s.ps41->quest_sampled_views.data(),
          uint32_t(s.ps41->quest_sampled_views.size()));
      z.pending=true;s.fold_wait=true;f1=false;
    }
  }
#endif
  if (f1) NdR4F1(command_buffer, s12);
#if REX_PLATFORM_ANDROID
  if(meter252)s.m252.df+=cx252::Ns()-f252;
#endif
  if ((f1 || s.path == 2) && o.armed == kNdR4ItemO1 && o.item == kNdR4ItemO1 && o.building) {
    if (s12 && s.stage == NdR4State::kWritten) {
      NdR4OracleCopy(command_buffer, s12->resource.image, s12->layout);
      NdR4OracleCopy(command_buffer, s.c1.image, s.c1.layout);
      o.note = fmt::format("path={} alt={}", s.path == 2 ? "f0" : "f1", o.alt == 1 ? 1 : 0);
      NdR4OracleCommit(command_buffer);
    } else {
      o.building = false;
      NdLog(fmt::format("nd-r4-oracle-skip item=o1 f={} reason=not-written", s.frame));
    }
  }
}

// ---------------------------------------------------------------- R4 --
// The stereo treatment of an eye-size colour scope on `surface` (the frame's eye areas).
template <typename Surface>
quest_stereo::ScopeTreatment NdR4SurfaceTreatment(VkCommandBuffer command_buffer, const Surface& surface) {
  VkRenderingAttachmentInfo a{};
  a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  a.imageView = surface.resource.view;
  a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {surface.width, surface.height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &a;
  return quest_stereo::GetScopeTreatment(command_buffer, info);
}

// E1 (NdR4BeforeCommand at the first command attaching S2, no scope open): the area gate, the g0
// sample, then S2 and S12 exchange their images (S2 = S, S12 = C) until E2.
void Gta4NativeGraphicsSystem::NdR4RenameE1(VkCommandBuffer command_buffer) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  s.rn = false;  // decided here, once
  NativeSurfaceImage* s2 = s.rn_s2;
  NativeSurfaceImage* s12 = s.rn_s12;
  const auto refuse = [&](uint32_t why) {
    ++s.rn_reasons[why < kNdR4RenameReasonCount ? why : 0];
    if (o.armed == kNdR4ItemG0)
      NdLog(fmt::format("nd-r4-oracle-skip item=g0 f={} reason=rename-{}", s.frame,
                        kNdR4RenameReasonNames[why < kNdR4RenameReasonCount ? why : 0]));
  };
  if (!s2 || !s12 || !s2->resource.image || !s12->resource.image || !s2->resource.view ||
      !s12->resource.view || s2->resource.image == s12->resource.image) {
    refuse(kNdR4RnEarly);
    return;
  }
  // The images are still the ones the previous P7 / P12 cleared (latched at the frame start;
  // nothing may have moved them since), and the planned swaps 274 / 812 trade S2 / S12 with one
  // texture T, neither executed yet: E2 and the frame-exit fix-up rely on exactly that.
  if (NativeVulkanHandleIdentity(s2->resource.image) != s.rn_hist.p7.image ||
      NativeVulkanHandleIdentity(s12->resource.image) != s.rn_hist.p12.image) {
    refuse(kNdR4RnImages);
    return;
  }
  // The latch's owner gate again (by the plan's induction it cannot have changed; a claim
  // through a path the plan does not model would show here).
  if (NdR4OwnsPlacement(native_placement_owners_, s12)) {
    refuse(kNdR4RnOwner);
    return;
  }
  const auto planned = [&](const NativeCommand* c) -> const PlannedResolveSwap* {
    if (!c || c->resolve_swap >= planned_resolve_swaps_.size()) return nullptr;
    const PlannedResolveSwap& p = planned_resolve_swaps_[c->resolve_swap];
    return p.command == c ? &p : nullptr;
  };
  const PlannedResolveSwap* p274 = planned(s.r274);
  const PlannedResolveSwap* p812 = planned(s.r812);
  if (!p274 || !p812 || p274->executed || p812->executed || p274->surface != s2 || p812->surface != s12 ||
      !p274->texture || p274->texture != p812->texture) {
    refuse(kNdR4RnEarly);
    return;
  }
  const quest_stereo::ScopeTreatment tr = NdR4SurfaceTreatment(command_buffer, *s2);
  const uint32_t why = NdR4RenameAreaGate(s.rn_hist, tr.kind == 1, tr.dead_skip, tr.multiview,
                                          NdR4RectOf(tr.left_area), NdR4RectOf(tr.right_area));
  if (why != kNdR4RnOk) {
    refuse(why);
    return;
  }
  ++s.rn_reasons[kNdR4RnOk];
  // g0: C (S2's image) and S (S12's) over this frame's eye area: equal (V7 == V12 there).
  // alt 5 (the positive control of the routing - alt 4 cannot tell a G-buffer that wrote S from one
  // that wrote C through a stale attachment view: both differ): C now (part 0) and C after the
  // G-buffer (part 1, NdR4BeforeCommand; S12 holds C then) - equal: nothing wrote C.
  if (o.armed == kNdR4ItemG0 && o.alt != 4 &&
      NdR4OracleBegin(kNdR4ItemG0, s2->width, s2->height, NdR4AreasOf(tr).get(), tr.foveated)) {
    NdR4OracleCopy(command_buffer, s2->resource.image, s2->layout);
    if (o.alt == 5) {
      o.note = fmt::format("alt=5 at=e1+after_gbuffer (C unchanged: 0 required) hist_f={}", s.rn_hist.frame);
      s.g0_alt_due = true;  // (the sample stays open until then)
    } else {
      NdR4OracleCopy(command_buffer, s12->resource.image, s12->layout);
      o.note = fmt::format("alt=0 at=e1 hist_f={}", s.rn_hist.frame);
      NdR4OracleCommit(command_buffer);
    }
  }
  if (o.armed == kNdR4ItemG0 && o.alt == 4) s.g0_alt_due = true;
  s.rn_t = p274->texture;
  s.rn_c = s2->resource.image;
  s.rn_s = s12->resource.image;
  s.rn_treat = tr;
  NdR4ExchangeSurfaces(*s2, *s12);
  MarkNativeSurfaceImageUsed(*s2);
  MarkNativeSurfaceImageUsed(*s12);
  s.rn_e1 = true;
  // (Bit 4 keeps the per-command hooks alive if R4 refuses at ps41 later: E2 must still run.)
  nd_r4_frame_ |= 4u;
  ++s.rn_cnt[kNdR4RnCE1];
}

// E2 (NdR4BeforeCommand at ps31, no scope open): ps31's bookkeeping, then S12 and T exchange their
// images (S12 = S, T = C: the old path's roles from here on); NdR4AtDraw then skips ps31.
void Gta4NativeGraphicsSystem::NdR4RenameE2(VkCommandBuffer command_buffer, const NativeCommand& command) {
  NdR4State& s = *nd_r4_;
  NativeSurfaceImage* s12 = s.rn_s12;
  NativeTextureImage* t = nullptr;
  bool swapped274 = false;
  if (s.r274 && s.r274->resolve_swap < planned_resolve_swaps_.size()) {
    const PlannedResolveSwap& p = planned_resolve_swaps_[s.r274->resolve_swap];
    swapped274 = p.command == s.r274 && p.executed;
    t = p.texture;
  }
  if (!swapped274 || !t || !command.pipeline_state) {
    // (The frame exit undoes E1 before the remaining swaps run; ps31 records as usual.)
    ++s.rn_cnt[kNdR4RnCLost];
    NdLog(fmt::format("nd-r4: rename E2 impossible at ps31 f={} (274 executed {})", s.frame,
                      swapped274 ? 1 : 0));
    return;
  }
  if (t->resource.image != s.rn_s || s12->resource.image != s.rn_c) {
    ++s.rn_cnt[kNdR4RnCLost];
    NdLog(fmt::format("nd-r4: rename E2 images moved f={} t_holds_s={} s12_holds_c={}", s.frame,
                      t->resource.image == s.rn_s ? 1 : 0, s12->resource.image == s.rn_c ? 1 : 0));
  }
  // ps31's area (P10) must be the G-buffer's: the old S got the copy exactly there.
  const quest_stereo::ScopeTreatment tr = NdR4SurfaceTreatment(command_buffer, *s12);
  if (tr.kind != 1 || tr.dead_skip || !NdR4SameRect(tr.left_area, s.rn_treat.left_area) ||
      !NdR4SameRect(tr.right_area, s.rn_treat.right_area)) {
    ++s.rn_cnt[kNdR4RnCLost];
    NdLog(fmt::format("nd-r4: rename P10 area differs f={} p10=[{}/{}] gbuf=[{}/{}] dead={}", s.frame,
                      NdR4RectText(tr.left_area), NdR4RectText(tr.right_area),
                      NdR4RectText(s.rn_treat.left_area), NdR4RectText(s.rn_treat.right_area),
                      tr.dead_skip ? 1 : 0));
  }
  // P9: S12's lazy materialization from 813 as the old path's scope begin would run it - through
  // NdR4Mat812 (bookkeeping only; rn_at_ps31 admits it whatever R4 decided at ps41).
  const SurfaceDescriptor& d = command.pipeline_state->render_targets[0];
  s.rn_at_ps31 = true;
  PrepareSurfaceContent(command_buffer, *s12, d, false, s.frame, command.render_phase);
  s.rn_at_ps31 = false;
  NdR4ExchangeSurfaceTexture(*s12, *t);
  t->last_used_frame = std::max(t->last_used_frame, active_texture_frame_);
  StageNativeTextureFlightResources(*t);
  MarkNativeSurfaceImageUsed(*s12);
  // ps31's own bookkeeping: the colour claim of its draw, its sampled views.
  ClaimSurfaceContent(*s12, d, false, s.frame, command.render_phase,
                      NativePlacementOwner::WriteKind::kDrawColor);
  quest_stereo::NoteSampledViews(command_buffer, command.quest_sampled_views.data(),
                                 uint32_t(command.quest_sampled_views.size()));
  s.rn_e2 = true;
  s.rn_skip_ps31 = true;
  ++s.rn_cnt[kNdR4RnCE2];
}

// R3 D2 at VRS >= 2x2 (nd_r3_chain.inc, prepare): may D2 trust D1's dropped writes of G although
// eye depth scopes may be foveated? Yes when R4 + 0x10 with the D1 plan is asked for and the last
// kNdR4P4TrustFrames recorded frames owned P4 with ps41 written by R4.
bool Gta4NativeGraphicsSystem::NdR4PredictsP4() const {
  if (!nd_r4_ || !NdR4WantsP4()) return false;
  return nd_r4_->p4_trust.Trusted();
}
// R4 + 0x10 with D1 asked for (the cvars only). D2's prepare trusts D1's drops on this and takes
// them over (g_nd_r3_plan.d2_through_frame): the record side keeps the frame exact whatever R4
// decides (nd_r3_plan.inc NdR3D1Defer / NdR3D1Ps41 / NdR3DebtScope).
bool Gta4NativeGraphicsSystem::NdR4WantsP4() const {
  return NdR4P4Wanted(REXCVAR_GET(gta4_quest_nd_ps41), REXCVAR_GET(gta4_quest_nd_chain));
}

// Main loop, a draw before the scope split. True: the draw is not recorded (ps41 of a live frame).
bool Gta4NativeGraphicsSystem::NdR4AtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                          const NativeRenderingTarget& target, size_t command_index,
                                          bool rendering, bool diag, uint32_t submitted_frame) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  const auto treatment_of = [&](const NativeRenderingTarget& t) {
    std::array<VkRenderingAttachmentInfo, kRenderTargetCount> colours{};
    uint32_t count = 0;
    for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
      VkRenderingAttachmentInfo& a = colours[i];
      a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
      if (t.color_attachment_mask & (1u << i)) {
        a.imageView = t.color_views[i];
        a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        count = i + 1;
      }
    }
    VkRenderingAttachmentInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth.imageView = t.depth_view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea.extent = {t.width, t.height};
    info.layerCount = 1;
    info.colorAttachmentCount = count;
    info.pColorAttachments = count ? colours.data() : nullptr;
    const bool ds = t.depth_stencil_attachment_active && t.depth_view;
    info.pDepthAttachment = ds ? &depth : nullptr;
    info.pStencilAttachment = ds && t.depth_surface && (t.depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT)
                                  ? &depth : nullptr;
    return quest_stereo::GetScopeTreatment(command_buffer, info);
  };
  // X1: the composite's stage 0 sampler (once per log window).
  if (s.x_log_due && s.x1_comp.empty()) {
    const uint64_t ps = NdR4PsHash(command);
    if ((ps == kNdR4Composite0 || ps == kNdR4Composite1) && command.textures[0]) {
      const auto it = native_texture_images_.find(command.textures[0]->generation);
      if (it != native_texture_images_.end()) {
        NativeSamplerKey key{};
        GetOrCreateSampler(command.texture_fetches[0], it->second.get(), &key);
        s.x1_comp = fmt::format("{:016X} s0={} mips={}", ps, NdR4SamplerText(key), it->second->mip_levels);
      }
    }
  }
  if (&command == s.ps31) {
    s.ps31_index = command_index;
    s.ps31_target = target;
    s.ps31_have = true;
    if (s.rn_skip_ps31) {
      // R4: E2 ran (S12 holds S = RT2 of the G-buffer): P10 is not recorded. F1 follows at the
      // next command as in R4 (target = S12 = S).
      s.rn_skip_ps31 = false;
      ++s.rn_cnt[kNdR4RnCPs31];
      return true;
    }
    if (o.armed == kNdR4ItemO2 || o.armed == kNdR4ItemO3) {
      s.p10 = treatment_of(target);  // (only the O2 / O3 areas read it)
      s.o2_due = true;
    }
    if (s.x_log_due) {
      std::string text;
      if (command.textures[0]) {
        const auto it = native_texture_images_.find(command.textures[0]->generation);
        if (it != native_texture_images_.end()) {
          NativeSamplerKey key{};
          GetOrCreateSampler(command.texture_fetches[0], it->second.get(), &key);
          text = fmt::format("s0={} mips={}", NdR4SamplerText(key), it->second->mip_levels);
        }
      }
      const ConstantStateVersion* pc =
          command.shader_state ? command.shader_state->pixel_constants.get() : nullptr;
      const auto bytes = pc ? pc->materialized : nullptr;
      constexpr size_t kC208 = 208u * 16u;
      if (bytes && bytes->size() >= kC208 + 16) {
        uint32_t z = 0, w = 0;
        std::memcpy(&z, bytes->data() + kC208 + 8, 4);
        std::memcpy(&w, bytes->data() + kC208 + 12, 4);
        z = __builtin_bswap32(z);
        w = __builtin_bswap32(w);
        text += fmt::format(" c208zw={:08X},{:08X} exact={}", z, w,
                            NdR4C208Exact(z, w, target.width, target.height) ? 1 : 0);
      } else {
        text += " c208zw=na";
      }
      s.x1_ps31 = text;
    }
    return false;
  }
  if (&command != s.ps41) return false;
  s.ps41_index = command_index;
  s.ps41_target = target;
  s.ps41_have = true;
  s.p5 = treatment_of(target);
  if (s.x_log_due) {
    std::string text;
    for (uint32_t stage = 0; stage < 2; ++stage) {
      if (!command.textures[stage]) continue;
      const auto it = native_texture_images_.find(command.textures[stage]->generation);
      if (it == native_texture_images_.end()) continue;
      NativeSamplerKey key{};
      GetOrCreateSampler(command.texture_fetches[stage], it->second.get(), &key);
      text += fmt::format("{}s{}={} mips={} fmt={}", text.empty() ? "" : " ", stage, NdR4SamplerText(key),
                          it->second->mip_levels, uint32_t(it->second->format));
    }
    s.x1_ps41 = text;
  }
  // X10: the RT2 image right before ps41 (after the G-buffer).
  if (o.armed == kNdR4ItemX10 && !s.live && !rendering && target.color_surfaces[2]) {
    NativeSurfaceImage* c = target.color_surfaces[2];
    if (NdR4OracleBegin(kNdR4ItemX10, c->width, c->height, NdR4AreasOf(s.p5).get(), s.p5.foveated)) {
      NdR4OracleCopy(command_buffer, c->resource.image, c->layout);
      o.note = "destructive=1";
      NdR4OracleCommit(command_buffer);
    }
  }
  if (!s.live) {
    if (o.armed == kNdR4ItemX6) s.x6_due = true;
    return false;
  }
  // ---- R4: may ps41 be left out here?
  const auto refuse = [&](uint32_t why) {
    ++s.rec[why < kNdR4RecCount ? why : 0];
    ++s.latch_reasons[kNdR4RRecord];
    s.stage = NdR4State::kRefused;
    s.live = false;
    nd_r4_frame_ &= uint8_t(~1u);  // (bit 4 stays on an R4 frame: E2 at ps31 still runs)
    if (s.rn_e1) ++s.rn_cnt[kNdR4RnCR4Refused];  // ps41 the old way into S2 = S: still exact
    if (s.bits & kNdR4NoPs41) ++s.np_reasons[kNdR4NpRecord];  // (0x20 needs R4's skip)
    return false;
  };
  if (rendering) return refuse(kNdR4RecOpen);
  if (diag) return refuse(kNdR4RecDiag);
  if (s.force & kNdR4ForcePs41) [[unlikely]] {  // (fault injection, applied)
    ++s.forced;
    return refuse(kNdR4RecForced);
  }
  NativeSurfaceImage* c = target.color_surfaces[2];
  if (target.color_attachment_mask != 0x4u || !c || !target.color_views[2] || target.is_reflection ||
      target.uses_presenter || target.samples != VK_SAMPLE_COUNT_1_BIT ||
      c->format != VK_FORMAT_R8G8B8A8_UNORM || c->width != target.width || c->height != target.height)
    return refuse(kNdR4RecShape);
  // P5's shape is colour + depth-stencil (d529): F1 / F0 bind Zr of that format with both aspects,
  // so the stock pipeline and FoveationFor see the same shape. Anything else stays today's.
  constexpr VkImageAspectFlags kDs = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  if (!target.depth_stencil_attachment_active || !target.depth_view || !target.depth_surface ||
      (target.depth_surface->aspect & kDs) != kDs || target.depth_format == VK_FORMAT_UNDEFINED)
    return refuse(kNdR4RecShape);
  if (!HasCurrentPlacementContent(*c, command.pipeline_state->render_targets[2], false, submitted_frame))
    return refuse(kNdR4RecContent);
  if (!HasCurrentPlacementContent(*target.depth_surface, command.pipeline_state->depth_stencil, true,
                                  submitted_frame))
    return refuse(kNdR4RecContent);
  // A (807) and T (I526 after the swap of 768), both sampled read-only.
  NativeTextureImage* a = nullptr;
  NativeTextureImage* t = nullptr;
  if (command.textures[0]) {
    const auto it = native_texture_images_.find(command.textures[0]->generation);
    if (it != native_texture_images_.end()) a = it->second.get();
  }
  if (command.textures[1]) {
    const auto it = native_texture_images_.find(command.textures[1]->generation);
    if (it != native_texture_images_.end()) t = it->second.get();
  }
  if (!a || !t || a == t || !a->resource.image || !t->resource.image ||
      a->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
      t->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || a->width != t->width ||
      a->height != t->height)
    return refuse(kNdR4RecTex);
  // Zr: an eye-size scratch D32S8 like d529 (the stock pipeline's depth format).
  const VkFormat zf = target.depth_format;
  if (s.zr.image && (s.zr.format != zf || s.zr.width != target.width || s.zr.height != target.height))
    nd_dr::DestroyImage(s.device, s.zr);
  if (!s.zr.image &&
      !nd_dr::CreateImage(s.device, zf, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
                          target.width, target.height, s.zr))
    return refuse(kNdR4RecZr);
  if (s.p5.dead_skip) return refuse(kNdR4RecDead);
  if (s.p5.multiview) return refuse(kNdR4RecMultiview);
  if (s.p5.kind != 1) return refuse(kNdR4RecNotEye);
  // Applied: the old draw's bookkeeping. the scope's depth LOAD consumed d529 (outside a
  // scope: dead::ConsumeViews), as D1a; the colour LOAD consumes nothing; the sampled views are
  // noted by the re-recorded draw (F1 / F0).
  quest_stereo::NoteSampledViews(command_buffer, &target.depth_view, 1);
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    if (NativeColorWriteMaskForTarget(target.color_write_mask, index) != 0 &&
        target.color_surfaces[index])
      ClaimSurfaceContent(*target.color_surfaces[index], command.pipeline_state->render_targets[index],
                          false, submitted_frame, command.render_phase,
                          NativePlacementOwner::WriteKind::kDrawColor);
  }
  s.a_tex = a;
  s.t_tex = t;
  s.a_image = a->resource.image;
  s.b_image = t->resource.image;
  s.stage = NdR4State::kSkipped;
  ++s.c[kNdR4CSkipped];
  // 0x20 (nd_r4_plan_logic.h "0x20"): ps41 is not recorded later either when the plan's reader scan
  // and this frame's facts allow mode 4 on every reader of 812.a. Bookkeeping above (claims, d529's
  // consumption) as R4; P7 stays deferred to P12 (stage kSkipped until 812: NdR4AtResolve); the note
  // of ps41's sampled views that F1 / F0's re-recorded draw made is made here.
  if (s.bits & kNdR4NoPs41) {
    NdR4NpFacts f;
    f.composite_filter = REXCVAR_GET(gta4_quest_composite_filter);
    f.modern = modern_shader_frame_.settings().enabled;
    // (temporal_composite_mode: set by PrepareTemporalFrame before recording. split_postfx_applied is not
    // read here - RecordNativeFrame assigns it when the composite itself is recorded, after ps41; the split
    // postfx needs modern shaders, so `modern` above is its gate.)
    for (uint32_t k = 0; k < s.np_comps; ++k) {
      const NativeCommand* c = s.np_comp[k];
      if (!c || c->temporal_composite_mode) f.composites_plain = false;
    }
    f.oracle_o1 = o.armed == kNdR4ItemO1;
    const uint32_t why = NdR4NoPs41Gate(s.np.reason, s.np_prefix_bad, f);
    ++s.np_reasons[why < kNdR4NpReasonCount ? why : kNdR4NpPlan];
    if (why == kNdR4NpOk) {
      quest_stereo::NoteSampledViews(command_buffer, command.quest_sampled_views.data(),
                                     uint32_t(command.quest_sampled_views.size()));
      // (the watch of 812's readers starts at 812 - NdR4AtResolve -, not here: ps31 reads T in (274, 812))
      s.nops41 = true;
      if(s.cx_plan && s.plan_frame==s.frame) {s.cx_applied=true;++s.cx.applied;}
      s.np_t = s.plan.t;
      return true;
    }
  }
  // R4: the shared constant block as P5 would have built it (the fold's guard).
  if (s.fold_frame) {
    s.p5_mask = target.color_attachment_mask;
    s.shared_p5_ok = NdR4SharedBytes(command, target, false, s.shared_p5.data());
  }
  if (o.armed == kNdR4ItemO1) NdR4O1Reference(command_buffer, command, target);
  return true;
}

// ---------------------------------------------------------------- F1 / F0 --
// ps41 (the planned command) the stock way into [-, -, colour] + Zr, its own scope.
bool Gta4NativeGraphicsSystem::NdR4RecordPs41(VkCommandBuffer command_buffer, VkImageView colour,
                                              VkFormat format, bool* treat_same) {
  NdR4State& s = *nd_r4_;
  if (!s.ps41 || !s.ps41_have || !colour || !s.zr.image || format != s.ps41_target.color_formats[2])
    return false;
  const auto& dfn = s.device->functions();
  NativeRenderingTarget t = s.ps41_target;
  t.color_views[2] = colour;
  t.depth_view = s.zr.view;
  t.depth_format = s.zr.format;
  t.depth_stencil_attachment_active = true;
  std::array<VkRenderingAttachmentInfo, kRenderTargetCount> colours{};
  uint32_t count = 0;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
    VkRenderingAttachmentInfo& a = colours[i];
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if (t.color_attachment_mask & (1u << i)) {
      a.imageView = t.color_views[i];
      a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      count = i + 1;
    }
  }
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = s.zr.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {t.width, t.height};
  info.layerCount = 1;
  info.colorAttachmentCount = count;
  info.pColorAttachments = colours.data();
  info.pDepthAttachment = &depth;
  info.pStencilAttachment = &depth;
  const quest_stereo::ScopeTreatment tr = quest_stereo::GetScopeTreatment(command_buffer, info);
  if (treat_same)
    *treat_same = quest_stereo::SameScopeTreatment(tr, s.p5) && tr.foveated == s.p5.foveated;
  if (tr.dead_skip) ++s.c[kNdR4CF1Dead];
  // Zr: content irrelevant (depth off, stencil ALWAYS / KEEP): UNDEFINED -> attachment every time.
  NdLaBarrier(dfn, command_buffer, s.zr.image, s.zr.aspect, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
              kNdLaDepthStages, kNdLaDepthAccess);
  s.zr.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  NdDrHooks saved;
  NdDrSuspendHooks(saved);
  dfn.vkCmdBeginRendering(command_buffer, &info);
  const NativeCommand& head = *s.ps41;
  bool recorded = false;
  if (head.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
  else if (head.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, head, t.width, t.height, t, recording_resources_);
  else if (head.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(saved);
  return recorded;
}

// F1: right after P10 (or before 812): ps41 into S12.
void Gta4NativeGraphicsSystem::NdR4F1(VkCommandBuffer command_buffer, NativeSurfaceImage* s12) {
  NdR4State& s = *nd_r4_;
  if (s.stage != NdR4State::kSkipped) return;
  s.stage = NdR4State::kRefused;  // (written or lost below; never twice)
  if (!s12 || !s12->resource.image || !s12->resource.view) {
    ++s.c[kNdR4CLost];
    NdLog(fmt::format("nd-r4: F1 without S12 f={}", s.frame));
    return;
  }
  // The inputs ps41 samples are where P5 left them (P7 deferred: I526 in S2, SHADER_READ_ONLY).
  if (!s.a_tex || s.a_tex->resource.image != s.a_image ||
      s.a_tex->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    ++s.c[kNdR4CLost];
    NdLog(fmt::format("nd-r4: F1 input A moved f={}", s.frame));
    return;
  }
  const auto& dfn = s.device->functions();
  if (s12->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(s12->layout, s12->aspect);
    NdLaBarrier(dfn, command_buffer, s12->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, s12->layout,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, sync.stages, sync.access,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
    s12->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  } else if (!REXCVAR_GET(gta4_native_skip_attachment_barriers)) {
    // S12 is already an attachment: ps31's scope (F1 after P10) or P11's (F1 at
    // 812: f1_late / P11 never folded) wrote it and F1 LOADs it. The renderer's convention
    // (TransitionRenderingTarget) is a same-layout barrier between such scopes unless
    // gta4_native_skip_attachment_barriers; F1 had none (RAW / WAW on S12 across scopes).
    NdLaBarrier(dfn, command_buffer, s12->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
  }
  bool same = true;
  if (!NdR4RecordPs41(command_buffer, s12->resource.view, s12->format, &same)) {
    ++s.c[kNdR4CLost];
    NdLog(fmt::format("nd-r4: F1 not recorded f={} fmt={}", s.frame, uint32_t(s12->format)));
    return;
  }
  if (!same) ++s.c[kNdR4CTreatNe];
  s.stage = NdR4State::kWritten;
  s.path = 1;
  ++s.c[kNdR4CF1];
#if REX_PLATFORM_ANDROID
  if(s.m252.on)++s.m252.plain;
#endif
}

// F0 (at 274, P7 not deferrable): ps41 into C (held by T after the swap) before I526 is cleared.
bool Gta4NativeGraphicsSystem::NdR4F0(VkCommandBuffer command_buffer) {
  NdR4State& s = *nd_r4_;
  NativeTextureImage* t = s.t_tex;
  if (s.stage != NdR4State::kSkipped || !t || !t->resource.image || !t->resource.view ||
      t->resource.image == s.b_image)
    return false;
  const auto& dfn = s.device->functions();
  const VkImageLayout was = t->layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(was, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, t->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, was,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, sync.stages, sync.access,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
  bool same = true;
  const bool ok = NdR4RecordPs41(command_buffer, t->resource.view, t->format, &same);
  NdLaBarrier(dfn, command_buffer, t->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, was, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              kNdLaColourAccess, sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT);
  s.stage = ok ? NdR4State::kWritten : NdR4State::kRefused;
  if (!ok) {
    ++s.c[kNdR4CLost];
    NdLog(fmt::format("nd-r4: F0 not recorded f={}", s.frame));
    return false;
  }
  if (!same) ++s.c[kNdR4CTreatNe];
  s.path = 2;
  ++s.c[kNdR4CF0];
  return true;
}

// ---------------------------------------------------------------- P7 --
// RecordResolveClears, a colour clear about to be recorded (before its attachment barrier). True:
// deferred (the caller records neither the barrier nor the scope; the bookkeeping runs).
bool Gta4NativeGraphicsSystem::NdR4AtResolveClear(VkCommandBuffer command_buffer,
                                                  const NativeCommand& command,
                                                  NativeSurfaceImage& surface,
                                                  const ResolveCommand& resolve, bool explicit_clear,
                                                  VkAttachmentLoadOp load, bool full,
                                                  uint32_t submitted_frame) {
  NdR4State& s = *nd_r4_;
  (void)submitted_frame;
  const int slot = &command == s.r768 ? 0 : &command == s.r274 ? 1 : &command == s.r812 ? 2 : -1;
  if (slot < 0) return false;
  // (the treatment query takes the stereo lock; only X3 and the P7 deferral need it.)
  const bool p7_due = slot == 1 && s.live && s.stage == NdR4State::kSkipped;
  // R4: P12's facts (history of the next frame) and, on a rename frame, its area check.
  const bool p12_fact = slot == 2 && (s.bits & kNdR4Rename) && (s.live || s.rn_e1);
  if (!s.dry && !p7_due && !p12_fact) return false;
  VkRenderingAttachmentInfo attachment{};
  attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  attachment.imageView = surface.resource.view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = load;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  for (uint32_t i = 0; i < 4; ++i)
    attachment.clearValue.color.float32[i] = std::bit_cast<float>(resolve.clear_color_bits[i]);
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {surface.width, surface.height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &attachment;
  const quest_stereo::ScopeTreatment tr = quest_stereo::GetScopeTreatment(command_buffer, info);
  // X3: the clear values and areas of 768 / 274 / 812.
  if (s.dry) {
    s.x3_seen[slot] = true;
    for (uint32_t i = 0; i < 4; ++i) s.x3_raw[slot][i] = resolve.clear_color_bits[i];
    s.x3_bits[slot] = fmt::format("{:08X},{:08X},{:08X},{:08X} full={} load={} expl={}",
                                  resolve.clear_color_bits[0], resolve.clear_color_bits[1],
                                  resolve.clear_color_bits[2], resolve.clear_color_bits[3], full ? 1 : 0,
                                  uint32_t(load), explicit_clear ? 1 : 0);
    s.x3_area[slot] = fmt::format("k{} {}/{}{}", tr.kind, NdR4RectText(tr.left_area),
                                  NdR4RectText(tr.right_area), tr.dead_skip ? " dead" : "");
  }
  if (p12_fact) {
    // P12 clears C (S12 holds it after the swap of 812) over this treatment's areas; recorded by the
    // caller unless the stereo layer dead-skips it.
    NdR4ClearFact& f = s.rn_next.p12;
    f = {};
    f.seen = true;
    f.eye = tr.kind == 1 && !tr.multiview;
    f.dead = tr.dead_skip;
    f.whole = !explicit_clear && load == VK_ATTACHMENT_LOAD_OP_CLEAR && full &&
              surface.aspect == VK_IMAGE_ASPECT_COLOR_BIT && surface.samples == VK_SAMPLE_COUNT_1_BIT;
    f.recorded = !tr.dead_skip;
    for (uint32_t i = 0; i < 4; ++i) f.bits[i] = resolve.clear_color_bits[i];
    f.left = NdR4RectOf(tr.left_area);
    f.right = NdR4RectOf(tr.right_area);
    f.image = NativeVulkanHandleIdentity(surface.resource.image);
    s.rn_next_s12 = &surface;
    // A rename frame: C keeps the G-buffer's area untouched (RT2 went into S) - the old C there was
    // RT2, cleared now. Equal only if this clear covers the frame's eye areas (the same windows).
    if (s.rn_e1 && s.rn_e2 &&
        (surface.resource.image != s.rn_c || f.dead || !f.whole ||
         !NdR4RectOf(s.rn_treat.left_area).Inside(f.left) ||
         !NdR4RectOf(s.rn_treat.right_area).Inside(f.right))) {
      ++s.rn_cnt[kNdR4RnCLost];
      NdLog(fmt::format("nd-r4: rename P12 does not clear C over the G-buffer area f={} image={} dead={} "
                        "whole={} p12=[{}/{}] gbuf=[{}/{}]",
                        s.frame, surface.resource.image == s.rn_c ? 1 : 0, f.dead ? 1 : 0, f.whole ? 1 : 0,
                        NdR4RectText(tr.left_area), NdR4RectText(tr.right_area),
                        NdR4RectText(s.rn_treat.left_area), NdR4RectText(s.rn_treat.right_area)));
    }
  }
  if (!p7_due) return false;
  // P7: the clear of I526 (the surface holds it after the swap of 274).
  const bool deferrable = surface.resource.image == s.b_image && !explicit_clear &&
                          load == VK_ATTACHMENT_LOAD_OP_CLEAR && full && !tr.multiview &&
                          surface.aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
                          surface.samples == VK_SAMPLE_COUNT_1_BIT;
  if (!deferrable) {
    NdLog(fmt::format("nd-r4: P7 not deferrable f={} image={} explicit={} load={} full={} mv={}: {}",
                      s.frame, surface.resource.image == s.b_image ? 1 : 0, explicit_clear ? 1 : 0,
                      uint32_t(load), full ? 1 : 0, tr.multiview ? 1 : 0, s.nops41 ? "recorded (0x20)" : "F0"));
    // (0x20: no ps41 is owed - P7 is simply recorded here, as the old path does.)
    if (!s.nops41) NdR4F0(command_buffer);
    return false;
  }
  if (s.ledger.open) {
    // (never expected: a clear of the previous frame still open) paid first.
    NdR4PayP7(command_buffer, kNdR4P7AtDefer);
  }
  NdR4State::P7& p = s.p7;
  p.surface = &surface;
  p.image = surface.resource.image;
  p.view = surface.resource.view;
  p.value = attachment.clearValue;
  p.width = surface.width;
  p.height = surface.height;
  p.treat = tr;
  for (uint32_t i = 0; i < 4; ++i) p.bits[i] = resolve.clear_color_bits[i];
  s.ledger.Defer(s.frame, tr.dead_skip, true, false);
  ++s.c[kNdR4CP7Deferred];
  // O5 opens here, in the area of the P7 clear itself; its reads are taken at P12 right before and
  // after the payment (NdR4AtResolve: B == A before - nobody touched I526 in (274, P12) - and
  // B == V7 after). (the "before" read used to be taken here, at the deferral point, which proves
  // nothing about the interval the deferral opens.)
  NdR4State::Oracle& o = s.o;
  if (o.armed == kNdR4ItemO5 && s.a_tex &&
      NdR4OracleBegin(kNdR4ItemO5, surface.width, surface.height, NdR4AreasOf(tr).get(), tr.foveated)) {
    for (uint32_t i = 0; i < 4; ++i) o.v7[i] = NdR4Unorm8(p.value.color.float32[i]);
    if (o.alt == 3) {
      // Negative control: both reads and the "after" read at the deferral point (V7 not there yet).
      NdR4OracleCopy(command_buffer, surface.resource.image, surface.layout);
      NdR4OracleCopy(command_buffer, s.a_tex->resource.image, s.a_tex->layout);
      NdR4OracleCopy(command_buffer, surface.resource.image, surface.layout);
      o.note = "alt=3";
      NdR4OracleCommit(command_buffer);
    }
  }
  return true;
}

// Top of RecordResolve (outside scopes). At 274: a swap that will not take the fast path
// (RecordResolve then resolves the placement owner's content into T, which overwrites the code the
// old ps41 wrote into C at P5 - F1 after ps31 would put it back) gets ps41 the old way into C right
// now, before the swap (F0 before 274: inputs, target and constants as at P5; P7 is then recorded
// as usual). At 812: F1 if still due, then the P7 payment with O5's reads around it.
void Gta4NativeGraphicsSystem::NdR4AtResolve(VkCommandBuffer command_buffer, const NativeCommand& command) {
  NdR4State& s = *nd_r4_;
  // 0x20 prefix watch (the frame after a nops41 frame's 812): ends at the first resolve into T - its image
  // moves on (768 swaps it into S0) - or at the planned 768. (Called on non-live frames too while it runs.)
  if (nd_r4_comp4_) {
    // (s.r768 only when this frame was planned: otherwise it is an old frame's pointer)
    s.npw.AtResolve(command.resolve_destination ? command.resolve_destination->generation : 0,
                    s.plan_frame == s.frame && &command == s.r768);
    nd_r4_comp4_ = s.npw.Active();
  }
  if (!s.live) return;
  NdR4State::Oracle& o = s.o;
  if (&command == s.r274) {
    // (0x20: a slow 274 swap overwrites C with the owner's content - with no code to keep, nothing to do.)
    if (s.stage != NdR4State::kSkipped || s.nops41) return;
    // RecordResolve's fast-swap condition (content_ready), evaluated before it runs.
    bool fast = false;
    NativeSurfaceImage* c = s.ps41_have ? s.ps41_target.color_surfaces[2] : nullptr;
    if (command.resolve_destination && command.bytes.size() >= sizeof(ResolveCommand) &&
        command.resolve_swap < planned_resolve_swaps_.size()) {
      ResolveCommand r;
      std::memcpy(&r, command.bytes.data(), sizeof(r));
      r.flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
      const auto it = native_texture_images_.find(command.resolve_destination->generation);
      const PlannedResolveSwap& plan = planned_resolve_swaps_[command.resolve_swap];
      const NativePlacementOwner* owner = FindPlacementOwner(r.source, false);
      fast = (r.flags & 7u) != 4u && it != native_texture_images_.end() && !plan.executed &&
             plan.texture == it->second.get() && plan.surface && plan.surface == c && owner &&
             owner->image == plan.surface && plan.surface->ever_written &&
             plan.surface->aspect_content.Has(VK_IMAGE_ASPECT_COLOR_BIT);
    }
    if (fast) return;
    ++s.c[kNdR4CF0Pre];
    NdLog(fmt::format("nd-r4: 274 swap not fast f={}: ps41 into C before it (F0)", s.frame));
    if (o.building && o.item == kNdR4ItemO1) {
      // (S12 will hold the owner's content, not C + code: O1's comparison does not apply.)
      o.building = false;
      NdLog(fmt::format("nd-r4-oracle-skip item=o1 f={} reason=slow-274", s.frame));
    }
    s.stage = NdR4State::kRefused;
    if (!c || !c->resource.image || !c->resource.view || c->resource.image == s.b_image) {
      ++s.c[kNdR4CLost];
      NdLog(fmt::format("nd-r4: F0 before 274 without C f={}", s.frame));
      return;
    }
    const auto& dfn = s.device->functions();
    if (c->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
      const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(c->layout, c->aspect);
      NdLaBarrier(dfn, command_buffer, c->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, c->layout,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, sync.stages, sync.access,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
      c->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    bool same = true;
    if (!NdR4RecordPs41(command_buffer, c->resource.view, c->format, &same)) {
      ++s.c[kNdR4CLost];
      NdLog(fmt::format("nd-r4: F0 before 274 not recorded f={}", s.frame));
      return;
    }
    if (!same) ++s.c[kNdR4CTreatNe];
    s.stage = NdR4State::kWritten;
    s.path = 2;
    ++s.c[kNdR4CF0];
    return;
  }
  if (&command != s.r812) return;
  NativeSurfaceImage* s12 = s.ps31_have ? s.ps31_target.color_surfaces[0] : nullptr;
  // 0x20: ps41 is done with (not recorded); the P7 payment below runs as on every R4 frame. From here (812
  // swaps S12 = C + stipple .a into T) the draws reading T get mode 4 / are watched to the frame's end.
  if (s.nops41) {
    if (s.stage == NdR4State::kSkipped) {
      s.stage = NdR4State::kWritten;
      s.path = 4;
    }
    s.np_812 = true;
    s.npw.At812(s.np_t);
    nd_r4_comp4_ = true;
  }
  // F1 still due: no command after ps31, or P11 never began / its re-record failed. Exact after
  // P11 too: the planner proves the P11 draws neither write .a nor read destination alpha.
  const bool late = s.stage == NdR4State::kSkipped;
  s.fold_wait = false;
  if (late) {
    if (s.fold_frame) ++s.c[kNdR4CFoldLate];
    NdR4F1(command_buffer, s12);
  }
  // O1 read after P11 (fold, or F1 at 812): P11 changed .rgb of S12, ps41 writes only .a.
  if (o.building && o.item == kNdR4ItemO1) {
    if (s12 && s.stage == NdR4State::kWritten && (s.path == 1 || s.path == 3)) {
      NdR4OracleCopy(command_buffer, s12->resource.image, s12->layout);
      NdR4OracleCopy(command_buffer, s.c1.image, s.c1.layout);
      o.alpha_only = true;
      o.note = fmt::format("path={} alt={} cmp=a",
                           s.path == 3 ? "fold" : late ? "f1_late" : "f1_scope", o.alt == 1 ? 1 : 0);
      NdR4OracleCommit(command_buffer);
    } else {
      o.building = false;
      NdLog(fmt::format("nd-r4-oracle-skip item=o1 f={} reason=not-written-812", s.frame));
    }
  }
  if (!s.ledger.open) return;
  const bool o5 = o.building && o.item == kNdR4ItemO5 && o.alt != 3 && s.p7.surface && s.a_tex &&
                  s.a_tex->resource.image == s.a_image;
  if (o5) {
    // Before the payment: B (I526) == A in the area (P2 copied RT0 = B into A; nobody since).
    NdR4OracleCopy(command_buffer, s.p7.image, s.p7.surface->layout);
    NdR4OracleCopy(command_buffer, s.a_image, s.a_tex->layout);
  }
  const bool paid = NdR4PayP7(command_buffer, kNdR4P7AtP12);
  if (o5) {
    NdR4OracleCopy(command_buffer, s.p7.image, s.p7.surface->layout);  // after: B == V7
    o.note = fmt::format("alt=0 paid={}", paid ? 1 : 0);
    NdR4OracleCommit(command_buffer);
  } else if (o.building && o.item == kNdR4ItemO5) {
    o.building = false;
    NdLog(fmt::format("nd-r4-oracle-skip item=o5 f={} reason=inputs", s.frame));
  }
}

// Records the deferred clear (outside scopes). Returns true when a clear was recorded.
bool Gta4NativeGraphicsSystem::NdR4PayP7(VkCommandBuffer command_buffer, uint32_t point) {
  NdR4State& s = *nd_r4_;
  NdR4State::P7& p = s.p7;
  // The surface holding the image now (in-frame: S2; next frame start: still S2 before 768).
  NativeSurfaceImage* surface = nullptr;
  if (p.surface) {
    for (const auto& candidate : native_surface_images_)
      if (candidate.get() == p.surface && candidate->resource.image == p.image) surface = candidate.get();
    if (!surface)
      for (const auto& candidate : native_surface_images_)
        if (candidate && candidate->resource.image == p.image) surface = candidate.get();
  }
  VkRenderingAttachmentInfo attachment{};
  attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  attachment.imageView = surface ? surface->resource.view : VK_NULL_HANDLE;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.clearValue = p.value;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {p.width, p.height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &attachment;
  bool same = false, dead = false;
  if (surface && surface->resource.view == p.view && surface->width == p.width && surface->height == p.height) {
    const quest_stereo::ScopeTreatment now = quest_stereo::GetScopeTreatment(command_buffer, info);
    same = quest_stereo::SameScopeTreatment(now, p.treat) ||
           (p.treat.dead_skip && now.dead_skip);
    dead = now.dead_skip;
  }
  const uint32_t action = s.ledger.PayAt(point, same, dead);
  // R4 history: P7 of this frame cleared I526 (which S2 holds from now to the next G-buffer).
  if ((s.bits & kNdR4Rename) && point == kNdR4P7AtP12) {
    NdR4ClearFact& f = s.rn_next.p7;
    f = {};
    f.seen = true;
    f.eye = p.treat.kind == 1 && !p.treat.multiview;
    f.dead = p.treat.dead_skip || dead;
    f.whole = true;  // (deferred only as a whole-surface load-op CLEAR, NdR4AtResolveClear)
    f.recorded = action == kNdR4P7Record;
    f.bits = p.bits;
    f.left = NdR4RectOf(p.treat.left_area);
    f.right = NdR4RectOf(p.treat.right_area);
    f.image = NativeVulkanHandleIdentity(p.image);
    s.rn_next_s2 = surface;
  }
  if (action == kNdR4P7Lost) {
    NdLog(fmt::format("nd-r4: P7 payment lost f={} at={} surface={} same={} dead={}", s.frame,
                      kNdR4P7PointNames[point < kNdR4P7PointCount ? point : 0], surface ? 1 : 0,
                      same ? 1 : 0, dead ? 1 : 0));
    return false;
  }
  if (action != kNdR4P7Record) return false;
  const auto& dfn = s.device->functions();
  if (surface->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface->layout, surface->aspect);
    NdLaBarrier(dfn, command_buffer, surface->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, surface->layout,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, sync.stages, sync.access,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
    surface->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  }
  dfn.vkCmdBeginRendering(command_buffer, &info);
  dfn.vkCmdEndRendering(command_buffer);
  return true;
}

// RecordResolve, a planned swap's content_ready (X11, dry frames).
void Gta4NativeGraphicsSystem::NdR4NoteSwap(const NativeCommand& command, bool content_ready,
                                            const NativeSurfaceImage* owner,
                                            const NativeSurfaceImage* surface) {
  NdR4State& s = *nd_r4_;
  if (!s.dry) return;
  const int slot = &command == s.r768 ? 0 : &command == s.r274 ? 1 : &command == s.r812 ? 2 : -1;
  if (slot < 0) return;
  ++s.x11_ready[slot][content_ready ? 1 : 0];
  if (slot == 1) ++(owner == surface ? s.x11_rt2_s2 : s.x11_rt2_other);
}

// ---------------------------------------------------------------- P9 --
// RecordSurfaceMaterialization. True: not recorded (bookkeeping done here).
bool Gta4NativeGraphicsSystem::NdR4Mat812(VkCommandBuffer command_buffer, const NativePlacementOwner& owner,
                                          NativeSurfaceImage& destination,
                                          const GuestSurfaceView& destination_view) {
  NdR4State& s = *nd_r4_;
  // A fold frame waiting for P11's scope begin: a materialization into S12 after ps31 (P11's
  // target resolution) writes S12 after the code in the old path and in R4 (F1 at the first
  // command after ps31). F1 now, before it (outside any scope here); then as usual.
  if (s.fold_wait && s.ps31_have && &destination == s.ps31_target.color_surfaces[0] && s.cur != s.ps31) {
    s.fold_wait = false;
    ++s.fold_fb[kNdR4FbMat];
    NdR4F1(command_buffer, &destination);
    return false;
  }
  if (!s.ps31 || s.cur != s.ps31 || !s.ps31->pipeline_state) return false;
  const SurfaceDescriptor& d = s.ps31->pipeline_state->render_targets[0];
  if (destination.descriptor.handle != d.handle && !(d.address && destination.descriptor.address == d.address))
    return false;
  if (s.dry) ++s.x11_mat812;
  // (R4: at E2 the materialization is dead whatever R4 decided - S12's image then is C, which P12
  // clears; S12 gets S, which the old path's P9 never touched outside ps31's copy.)
  if (!s.rn_at_ps31 && (!s.live || (s.stage != NdR4State::kSkipped && s.stage != NdR4State::kWritten))) {
    if (s.dry) ++s.c[kNdR4CMat812Would];
    return false;
  }
  NativeSurfaceImage* source = owner.image;
  if (!source) return false;
  // The old path's bookkeeping of a recorded materialization (no GPU work: ps31 overwrites the window).
  destination.ever_written = true;
  destination.aspect_content.Write(VK_IMAGE_ASPECT_COLOR_BIT, owner.serial,
                                   source->aspect_content.color.writer_serial);
  destination.materialized_placement = GetGuestPlacementKey(destination_view);
  destination.materialized_serial = owner.serial;
  native_placement_owners_[destination.materialized_placement] = {
      &destination,        destination_view,   owner.serial,    owner.frame,
      owner.command_index, owner.render_phase, owner.write_kind};
  // Exactly as the old path: only its image-copy branch consumes the source (the stereo
  // layer's SkipTransfer); the conversion pass (P9: f97 -> f37) samples through its own
  // descriptor set, which the earlier version does not see - no consumption there.
  const bool by_copy = REXCVAR_GET(gta4_native_materialize_by_copy) && owner.view == destination_view &&
                       source->format == destination.format && source->samples == VK_SAMPLE_COUNT_1_BIT &&
                       destination.samples == VK_SAMPLE_COUNT_1_BIT && source->width == destination.width &&
                       source->height == destination.height;
  if (by_copy && source->resource.view)
    quest_stereo::NoteSampledViews(command_buffer, &source->resource.view, 1);
  ++s.c[kNdR4CMat812];
  return true;
}

// ---------------------------------------------------------------- 0x20 --
// The draw samples T (holding a nops41 frame's 812: npw.t) at a used stage. Only while nd_r4_comp4_.
bool Gta4NativeGraphicsSystem::NdR4SamplesT(const NativeCommand& command) const {
  const uint64_t t = nd_r4_ && nd_r4_->npw.Active() ? nd_r4_->npw.t : 0;
  if (!t) return false;
  const uint32_t stages = uint32_t(std::min<size_t>(command.textures.size(), 32));
  for (uint32_t stage = 0; stage < stages; ++stage)
    if ((command.used_texture_mask >> stage & 1u) && command.textures[stage] &&
        command.textures[stage]->generation == t)
      return true;
  return false;
}

// BuildSharedConstantKey (nd_r4_comp4_: the watch - from a nops41 frame's 812 to its end, and in the next
// frame up to its first resolve into T), after the composite mode and before the bloom-off bit: a 7756 / 5D2A
// composite sampling T gets mode 4 (centre texel: no stipple filter - .w unread, nd_r4_plan_logic.h "0x20",
// host-proved by tests/nd_r4_composite_taint.py). Any other non-light draw sampling T there was not in the
// plan's census (or cannot be forced): counted comp_miss (+ prefix_miss in the next frame's prefix) and
// logged. A 7756 / 5D2A composite after 812 that does not sample T keeps its mode (counted comp_other).
// observe: no count. NOT called for an R113 R8 memo hit (r113_a.inc skips BuildSharedConstantKey): comp4 /
// comp_other / comp_miss count the memo misses only; the forced mode of a hit is right through the memo key's
// 0x200 (NdR4CompositeMemoBit, same predicate), and a miss draw is a memo miss on its first bind of the frame.
void Gta4NativeGraphicsSystem::NdR4CompositeKey(const NativeCommand& command,
                                                NativeSharedConstantSemanticKey& shared_key, bool observe) {
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
  const uint64_t ps = NdR4PsHash(command);
  if (NdR4IsLightPs(ps)) return;  // (RT2' .rgb only)
  if(ps==cx12::kPs && cx12::Observed(s,ps,command.pipeline_state,command.used_texture_mask,
      uint32_t(command.textures.size()),[&](uint32_t j)->const auto&{return command.textures[j];},observe)) return;
  const bool prefix = s.npw.phase == kNdR4NpWatchPrefix;
  const bool m19 = !command.temporal_composite_mode && QuestEdgeBlurComposite(ps) &&
                   REXCVAR_GET(gta4_quest_composite_filter) < 2;
  const uint32_t verdict = NdR4NpClassify(s.npw, ps, NdR4SamplesT(command), m19);
  if (verdict == kNdR4NpDrawNone) return;
  if (verdict == kNdR4NpDrawOther) {
    if (!observe) ++s.np_comp_other;
    return;
  }
  if (verdict == kNdR4NpDrawForce) {
    shared_key.split_postfx_applied = uint8_t(NdR4ForcedCompositeMode(m19, ps));
    if (!observe) ++s.np_comp4;
    return;
  }
  if (observe) return;
  ++s.np_comp_miss;
  if (prefix) ++s.np_prefix_miss;
  if (s.np_comp_miss <= 4)
    NdLog(fmt::format("nd-r4: 0x20 {} f={}: a draw reads 812 without mode 4 ps={:016X} temporal={} m19={}",
                      prefix ? "prefix (the previous frame's 812)" : "frame", s.frame, ps,
                      uint32_t(command.temporal_composite_mode), m19 ? 1 : 0));
  if (s.np_first.empty())
    s.np_first = fmt::format("comp_miss{} f{} ps={:016X}", prefix ? " prefix" : "", s.frame, ps);
}

// quest/cpu/r113_a.inc R113R8Gather (nd_r4_comp4_): the forced composites' memo key differs from the
// same draw's mode-3 block memoized earlier in the frame.
uint32_t Gta4NativeGraphicsSystem::NdR4CompositeMemoBit(const NativeCommand& command) const {
  return NdR4IsMode4Composite(NdR4PsHash(command)) && NdR4SamplesT(command) ? 0x200u : 0u;
}

// ---------------------------------------------------------------- oracle --
bool Gta4NativeGraphicsSystem::NdR4OracleBuffer(VkDeviceSize bytes) {
  NdR4State::Oracle& o = nd_r4_->o;
  const VkDeviceSize total = NdLaAlign(bytes, 256) + 256;
  if (o.buffer.buffer && o.buffer.capacity >= total) {
    o.consume_off = o.buffer.capacity - 256;
    return true;
  }
  if (o.buffer.buffer) DestroyNativeUploadBuffer(o.buffer);
  o.buffer = NativeUploadBuffer{};
  if (!CreateNativeUploadBuffer(NdLaAlign(total, 1u << 20), o.buffer, true)) {
    o.buffer = NativeUploadBuffer{};
    o.failed = true;
    NdLog("nd-r4-oracle: readback buffer creation failed (oracle off)");
    return false;
  }
  o.coherent = (nd_r4_->device->memory_types().host_coherent & (1u << o.buffer.memory_type)) != 0;
  o.consume_off = o.buffer.capacity - 256;
  NdLog(fmt::format("nd-r4-oracle: readback buffer {} MB", o.buffer.capacity >> 20));
  return true;
}

// Starts a sample: item, eye (alternating per item: k = this item's count of begun samples, eye =
// k & 1), the per-eye area of `treatment` (whole eye when the treatment is not an eye scope), room
// for 4 RGBA8 images of width x height.
bool Gta4NativeGraphicsSystem::NdR4OracleBegin(uint32_t item, uint32_t width, uint32_t height,
                                               const VkRect2D* areas, bool foveated) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  if (o.failed || o.pending || o.building || !width || !height) return false;
  o.part_bytes = NdLaAlign(VkDeviceSize(width) * height * 4, 256);
  if (!NdR4OracleBuffer(4 * o.part_bytes)) return false;
  o.item = item;
  // (o.samples & 1 pinned each rotating item to one eye.)
  o.k = o.schedule.Begin(item);
  o.eye = NdR4OracleEye(o.k);
  o.alpha_only = false;
  o.width = width;
  o.height = height;
  o.parts = 0;
  o.frame = s.frame;
  o.wframe = s.wframe;
  o.fsr = foveated;
  o.note.clear();
  const VkRect2D whole{{0, 0}, {width, height}};
  o.area = areas ? areas[o.eye] : whole;
  if (!o.area.extent.width || !o.area.extent.height) o.area = whole;
  o.building = true;
  return true;
}

// Appends one colour image (of the chosen eye) to the sample being built.
void Gta4NativeGraphicsSystem::NdR4OracleCopy(VkCommandBuffer command_buffer, VkImage image,
                                              VkImageLayout layout) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  if (!o.building || o.parts >= o.part.size() || !image) return;
  uint32_t layer = 0;
  VkImage eye_image = image;
  if (o.eye) {
    eye_image = quest_stereo::RightEye(image, &layer);
    if (!eye_image) {
      NdLog(fmt::format("nd-r4-oracle-skip item={} f={} reason=right-unavailable", kNdR4ItemNames[o.item], o.frame));
      o.building = false;
      return;
    }
  }
  const auto& dfn = s.device->functions();
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, VK_IMAGE_ASPECT_COLOR_BIT);
  // (Barriers on eye images are repeated on their twins by the stereo tape.)
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages, sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = o.parts * o.part_bytes;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
  copy.imageExtent = {o.width, o.height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, eye_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             o.buffer.buffer, 1, &copy);
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
              sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT | kNdLaColourAccess);
  o.part[o.parts] = copy.bufferOffset;
  ++o.parts;
}

void Gta4NativeGraphicsSystem::NdR4OracleCommit(VkCommandBuffer command_buffer) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  if (!o.building) return;
  o.building = false;
  if (!o.parts) return;
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  s.device->functions().vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0,
                                             nullptr);
  ++o.samples;
  ++s.c[kNdR4CSampled];
  o.pending = true;
  o.pending_slot = active_frame_slot_ & 1u;
  o.pending_latch = s.latch;
}

// O1 at ps41 (live, skipped): S = C' <- c528, D' <- d529 (+ debt (a)'s clear); V = ps41 the old
// way into [-, -, C'] + D'. The readback of S12 / C' follows after F1 (NdR4BeforeCommand).
void Gta4NativeGraphicsSystem::NdR4O1Reference(VkCommandBuffer command_buffer, const NativeCommand& command,
                                               const NativeRenderingTarget& target) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  const auto skip = [&](const char* why) {
    o.building = false;
    NdLog(fmt::format("nd-r4-oracle-skip item=o1 f={} reason={}", s.frame, why));
  };
  NativeSurfaceImage* c = target.color_surfaces[2];
  NativeSurfaceImage* ds = target.depth_stencil_attachment_active ? target.depth_surface : nullptr;
  if (!c || !NdR4OracleBegin(kNdR4ItemO1, c->width, c->height, NdR4AreasOf(s.p5).get(), s.p5.foveated)) return;
  if (!NdR3PlanScratch(s.device, s.c1, c->format, VK_IMAGE_ASPECT_COLOR_BIT, c->width, c->height) ||
      (ds && !NdR3PlanScratch(s.device, s.d1, ds->format, ds->aspect & kNdR3DepthStencil, ds->width,
                              ds->height))) {
    o.failed = true;
    return skip("objects");
  }
  const auto& dfn = s.device->functions();
  nd_dr::ConsumeTexel(dfn, command_buffer, s.c1, o.buffer.buffer, o.consume_off);
  if (ds) nd_dr::ConsumeTexel(dfn, command_buffer, s.d1, o.buffer.buffer, o.consume_off + 16);
  const NativeImageLayoutSynchronization cs = ImageLayoutSynchronization(c->layout, c->aspect);
  nd_dr::Seed(dfn, command_buffer, c->resource.image, c->layout, cs.stages, cs.access,
              VK_IMAGE_ASPECT_COLOR_BIT, s.c1);
  if (ds) {
    const NativeImageLayoutSynchronization dss = ImageLayoutSynchronization(ds->layout, ds->aspect);
    nd_dr::Seed(dfn, command_buffer, ds->resource.image, ds->layout, dss.stages, dss.access, s.d1.aspect, s.d1);
    // The old path's d529 at ps41: P4's values over P4's areas when its clear is debt (a).
    if (nd_r3_plan_ && NdR3DebtOpen(kNdR3DebtA) && nd_r3_plan_->d1.surface == ds) {
      const NdR3PlanState::D1Debt& d = nd_r3_plan_->d1;
      if (!quest_stereo::NdClearEyeDepthStencil(command_buffer, s.d1.view, d.aspects & s.d1.aspect, d.depth,
                                                d.stencil, NdR3VkRect(d.area.left), NdR3VkRect(d.area.right),
                                                d.area.kind == 1))
        return skip("debt-clear");
      NdLaBarrier(dfn, command_buffer, s.d1.image, s.d1.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kNdLaDepthStages, kNdLaDepthAccess,
                  kNdLaDepthStages, kNdLaDepthAccess);
    }
  }
  if (o.alt == 1) return;  // negative control: no V (C'.a = the G-buffer's RT2.a)
  // V: ps41 the old way into C' (+ D').
  NativeRenderingTarget t = target;
  t.color_views[2] = s.c1.view;
  if (ds) t.depth_view = s.d1.view;
  std::array<VkRenderingAttachmentInfo, kRenderTargetCount> colours{};
  uint32_t count = 0;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
    VkRenderingAttachmentInfo& a = colours[i];
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if (t.color_attachment_mask & (1u << i)) {
      a.imageView = t.color_views[i];
      a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      count = i + 1;
    }
  }
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = s.d1.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {t.width, t.height};
  info.layerCount = 1;
  info.colorAttachmentCount = count;
  info.pColorAttachments = colours.data();
  info.pDepthAttachment = ds && (s.d1.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
  info.pStencilAttachment = ds && (s.d1.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
  if (quest_stereo::GetScopeTreatment(command_buffer, info).dead_skip) return skip("replay-dead");
  NdDrHooks saved;
  NdDrSuspendHooks(saved);
  dfn.vkCmdBeginRendering(command_buffer, &info);
  bool recorded = false;
  if (command.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(saved);
  if (!recorded) return skip("replay-failed");
  s.c1.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}

// O3 after P10: S' consumed, cleared to a sentinel, ps31 replayed into it; S' vs S12.
void Gta4NativeGraphicsSystem::NdR4O3(VkCommandBuffer command_buffer, NativeSurfaceImage& s12) {
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  const auto skip = [&](const char* why) {
    o.building = false;
    NdLog(fmt::format("nd-r4-oracle-skip item=o3 f={} reason={}", s.frame, why));
  };
  if (!s.ps31 || !s.ps31_have || !NdR4OracleBegin(kNdR4ItemO3, s12.width, s12.height, NdR4AreasOf(s.p10).get(), s.p10.foveated)) return;
  if (!NdR3PlanScratch(s.device, s.s3, s12.format, VK_IMAGE_ASPECT_COLOR_BIT, s12.width, s12.height)) {
    o.failed = true;
    return skip("objects");
  }
  const auto& dfn = s.device->functions();
  nd_dr::ConsumeTexel(dfn, command_buffer, s.s3, o.buffer.buffer, o.consume_off);
  NdLaBarrier(dfn, command_buffer, s.s3.image, VK_IMAGE_ASPECT_COLOR_BIT, s.s3.layout,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
  s.s3.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  o.sentinel = NdR4O3SentinelOnes(o.k) ? 0xFFFFFFFFu : 0u;  // both sentinels on both eyes
  NativeRenderingTarget t = s.ps31_target;
  t.color_views[0] = s.s3.view;
  VkRenderingAttachmentInfo a{};
  a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  a.imageView = s.s3.view;
  a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  const float v = o.sentinel ? 1.0f : 0.0f;
  a.clearValue.color.float32[0] = a.clearValue.color.float32[1] = a.clearValue.color.float32[2] =
      a.clearValue.color.float32[3] = v;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {t.width, t.height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &a;
  if (quest_stereo::GetScopeTreatment(command_buffer, info).dead_skip) return skip("replay-dead");
  NdDrHooks saved;
  NdDrSuspendHooks(saved);
  dfn.vkCmdBeginRendering(command_buffer, &info);
  bool recorded = true;
  if (o.alt != 2) {  // alt 2: no replay (the sentinel stays: differences expected)
    const NativeCommand& head = *s.ps31;
    if (head.type == CommandType::kDrawIndexedPrimitive)
      recorded = RecordIndexedPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
    else if (head.type == CommandType::kDrawPrimitiveUp)
      recorded = RecordPrimitiveUp(command_buffer, head, t.width, t.height, t, recording_resources_);
    else if (head.type == CommandType::kDrawPrimitive)
      recorded = RecordPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
    else
      recorded = false;
  }
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(saved);
  if (!recorded) return skip("replay-failed");
  NdR4OracleCopy(command_buffer, s12.resource.image, s12.layout);
  NdR4OracleCopy(command_buffer, s.s3.image, s.s3.layout);
  o.note = fmt::format("sentinel={:08X} alt={}", o.sentinel, o.alt == 2 ? 1 : 0);
  NdR4OracleCommit(command_buffer);
}

// X10 (dry, whole-eye frame): the RT2 surface CLEARed to a sentinel before its first attachment
// this frame (P-2). DESTRUCTIVE for this frame (pixels the G-buffer does not write keep it).
void Gta4NativeGraphicsSystem::NdR4X10Seed(VkCommandBuffer command_buffer, const NativeCommand& command) {
  NdR4State& s = *nd_r4_;
  if (!command.pipeline_state || !(s.wframe & 2u)) return;
  // The slot of this command that attaches S2 (P-2 attaches it at RT2).
  NativeSurfaceImage* c = nullptr;
  for (uint32_t i = 0; i < kRenderTargetCount && !c; ++i) {
    const SurfaceDescriptor& d = command.pipeline_state->render_targets[i];
    if (!NdR4KeyOf(d).Same(s.plan.s2)) continue;
    if (const NativePlacementOwner* owner = FindPlacementOwner(d, false)) c = owner->image;
  }
  if (!c || !c->resource.view || c->aspect != VK_IMAGE_ASPECT_COLOR_BIT || c->format != VK_FORMAT_R8G8B8A8_UNORM) {
    NdLog(fmt::format("nd-r4-oracle-skip item=x10 f={} reason=surface", s.frame));
    return;
  }
  const auto& dfn = s.device->functions();
  if (c->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(c->layout, c->aspect);
    NdLaBarrier(dfn, command_buffer, c->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, c->layout,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, sync.stages, sync.access,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
    c->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  }
  VkRenderingAttachmentInfo a{};
  a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  a.imageView = c->resource.view;
  a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  for (uint32_t i = 0; i < 4; ++i) a.clearValue.color.float32[i] = float(kNdR4X10Sentinel[i]) / 255.0f;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {c->width, c->height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &a;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  dfn.vkCmdEndRendering(command_buffer);
  NdLog(fmt::format("nd-r4x: x10 sentinel f={} (destructive frame)", s.frame));
}

void Gta4NativeGraphicsSystem::NdR4OnSlotCompleted(uint32_t slot) {
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
  NdR4State::Oracle& o = s.o;
  if (!o.pending || slot != o.pending_slot || s.latch == o.pending_latch || !o.buffer.mapping) return;
  o.pending = false;
  if (!o.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.buffer.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  const auto inside = [&](uint32_t x, uint32_t y) {
    return int32_t(x) >= o.area.offset.x && int32_t(y) >= o.area.offset.y &&
           x < uint32_t(o.area.offset.x) + o.area.extent.width &&
           y < uint32_t(o.area.offset.y) + o.area.extent.height;
  };
  const uint32_t top = uint32_t(std::max(o.area.offset.y, 0));
  const uint8_t* p0 = o.buffer.mapping + o.part[0];
  const uint8_t* p1 = o.parts > 1 ? o.buffer.mapping + o.part[1] : nullptr;
  const uint8_t* p2 = o.parts > 2 ? o.buffer.mapping + o.part[2] : nullptr;
  uint64_t px = 0, win = 0, full = 0, adiff = 0, nz = 0, top_nz = 0, nz_full = 0, after = 0;
  std::string first;
  const auto note_first = [&](uint32_t x, uint32_t y, const uint8_t* a, const uint8_t* b) {
    if (!first.empty()) return;
    first = fmt::format("{},{}:{:02X}{:02X}{:02X}{:02X}/{:02X}{:02X}{:02X}{:02X}", x, y, a[0], a[1], a[2],
                        a[3], b[0], b[1], b[2], b[3]);
  };
  for (uint32_t y = 0; y < o.height; ++y) {
    for (uint32_t x = 0; x < o.width; ++x) {
      const size_t at = (size_t(y) * o.width + x) * 4;
      const bool in = inside(x, y);
      if (in) ++px;
      switch (o.item) {
        case kNdR4ItemO1:
        case kNdR4ItemO2:
        case kNdR4ItemO3:
        case kNdR4ItemO5:
        case kNdR4ItemG0: {
          if (!p1) break;
          const bool diff = o.alpha_only ? p0[at + 3] != p1[at + 3] : std::memcmp(p0 + at, p1 + at, 4) != 0;
          if (diff) {
            ++full;
            if (in) {
              ++win;
              note_first(x, y, p0 + at, p1 + at);
              if (p0[at + 3] != p1[at + 3]) ++adiff;
            }
          }
          // o1: the old ps41 output is C'.a; o5: B (after) vs V7.
          if (o.item == kNdR4ItemO1 && in && p1[at + 3]) {
            ++nz;
            if (y == top) ++top_nz;
          }
          if (o.item == kNdR4ItemO5 && p2 && in && std::memcmp(p2 + at, o.v7.data(), 4) != 0) ++after;
          break;
        }
        case kNdR4ItemX6:
          if (p0[at + 3]) {
            ++nz_full;
            if (in) {
              ++nz;
              if (y == top) ++top_nz;
            }
          }
          break;
        case kNdR4ItemX10:
          if (std::memcmp(p0 + at, kNdR4X10Sentinel, 4) == 0) {
            ++nz_full;
            if (in) ++nz;
          }
          break;
        default:
          break;
      }
    }
  }
  std::string tail;
  if (o.item == kNdR4ItemO5)
    tail = fmt::format(" after_diff={} v7={:02X}{:02X}{:02X}{:02X}", p2 ? std::to_string(after) : std::string("-"),
                       o.v7[0], o.v7[1], o.v7[2], o.v7[3]);
  if (o.item == kNdR4ItemX6) tail = fmt::format(" nz_full={}", nz_full);
  if (o.item == kNdR4ItemX10) tail = fmt::format(" sentinel_px={} sentinel_win={}", nz_full, nz);
  NdLog(fmt::format("nd-r4-oracle item={} f={} eye={} k={} px={} win_diff={} full_diff={} a_diff={} nz={} "
                    "top_nz={} fsr={} wframe={:#x} area={} first={} {}{}",
                    kNdR4ItemNames[o.item], o.frame, o.eye ? "R" : "L", o.k, px, win, full, adiff, nz,
                    top_nz, o.fsr ? 1 : 0, o.wframe, NdR4RectText(o.area), first.empty() ? "-" : first,
                    o.note, tail));
}

// ---------------------------------------------------------------- R4 --
// Shader registration (pixel shaders, any thread): keeps ps41's final SPIR-V (the four module
// sources of GetOrCreatePipeline's pixel_module_variant). No module is created here.
void Gta4NativeGraphicsSystem::NdR4RegisterShader(const NativeShader* shader, uint64_t hash,
                                                  const std::vector<uint32_t>& stock_early,
                                                  const std::vector<uint32_t>& stock_late,
                                                  const std::vector<uint32_t>& override_early,
                                                  const std::vector<uint32_t>& override_late) {
  if (!shader || hash != kNdR4Ps41) return;
  NdR4ShaderStore& store = NdR4Store();
  std::lock_guard lock(store.mutex);
  NdR4ShaderStore::Entry& e = store.entries[shader];
  if (e.hash == hash && !e.spirv[0].empty()) return;
  e = {};
  e.hash = hash;
  e.spirv = {stock_early, stock_late, override_early, override_late};
}

// GetOrCreatePipeline (key.nd_light_variant = kNdR4VariantReloc): the relocation module of the
// module index P5's key selects ((early_fragment_tests ? 4 : 0) + pixel_module_variant). The base
// is built exactly as the registration built that module: the source SPIR-V, plus
// AddSpirvEarlyFragmentTests for index >= 4 when the registration had made an early-tests module
// from it (otherwise the module block keeps the plain one, and so does this base). The variant is
// proven (nd_spirv_reloc.h) against that base. VK_NULL_HANDLE when not possible (logged once).
VkShaderModule Gta4NativeGraphicsSystem::NdR4RelocModule(const NativeShader* shader, uint8_t variant,
                                                         uint32_t index) {
  if (!shader || variant != kNdR4VariantReloc || index >= 8) return VK_NULL_HANDLE;
  NdR4ShaderStore& store = NdR4Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash) return VK_NULL_HANDLE;
  NdR4ShaderStore::Entry& e = it->second;
  if (e.tried[index]) return e.modules[index];
  e.tried[index] = 1;
  const std::vector<uint32_t>& source = e.spirv[index & 3u];
  const char* why = "";
  std::vector<uint32_t> words;
  nd_reloc::NdRelocInfo info;
  nd_reloc::NdRelocStatus status = nd_reloc::NdRelocStatus::kHeader;
  bool early = false;
  if (source.empty()) {
    why = "no-spirv";
  } else {
    std::optional<std::vector<uint32_t>> eft;
    if (index >= 4) eft = AddSpirvEarlyFragmentTests(source);
    early = eft.has_value();
    status = nd_reloc::NdSpirvRelocVariant(eft ? *eft : source, nd_reloc::kNdRelocPs41,
                                             nd_reloc::kNdRelocPs41Source, words, &info);
    if (status != nd_reloc::NdRelocStatus::kOk) why = info.why;
  }
  if (!words.empty()) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device)
      e.modules[index] = ui::vulkan::util::CreateShaderModule(vulkan_device, words.data(),
                                                              words.size() * sizeof(uint32_t));
    if (!e.modules[index]) why = "vkCreateShaderModule";
  }
  NdLog(fmt::format("nd-r4 reloc-module hash={:016X} index={} early={} status={}{}{} words={} outputs={} "
                    "moved={} src_id={} bda_fix={} module={}",
                    e.hash, index, early ? 1 : 0, nd_reloc::NdRelocStatusName(status), *why ? ":" : "",
                    why, words.size(), info.outputs.size(), info.changed_words, info.source_id,
                    REXCVAR_GET(gta4_quest_nd_bda_fix), e.modules[index] ? 1 : 0));
  return e.modules[index];
}

// DestroyShaderResources / teardown: the relocation modules (pipelines made from them stay valid).
void Gta4NativeGraphicsSystem::NdR4DestroyModules() {
  NdR4ShaderStore& store = NdR4Store();
  std::lock_guard lock(store.mutex);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (auto& [shader, e] : store.entries) {
    (void)shader;
    for (VkShaderModule& module : e.modules) {
      if (module && vulkan_device)
        vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
      module = VK_NULL_HANDLE;
    }
    e.tried = {};
  }
  store.entries.clear();
}

// GetOrCreateDrawPipeline of ps41' (nd_r4_cmd_ == &command): ps41's fixed state with the blend
// control of its P5 slot (2) at slot 0 (the others are not attached: zero, as the key zeroes
// them), the write-mask nibble likewise (the target, NdR4Ps41Draw, carries it at slot 0); the
// pipeline of GetOrCreatePipeline with the relocation module (key.nd_light_variant: its own
// native_pipelines_ entry, never a recipe). Synchronous on first use (the wait path).
VkPipeline Gta4NativeGraphicsSystem::NdR4Ps41Pipeline(const NativeCommand& command, uint32_t primitive_type,
                                                      const NativeRenderingTarget& target,
                                                      uint32_t user_pointer_stride,
                                                      bool primitive_restart_enable) {
  NdR4State& s = *nd_r4_;
  if (!command.pipeline_state) return VK_NULL_HANDLE;
  if (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    primitive_type = uint32_t(xenos::PrimitiveType::kTriangleList);
    primitive_restart_enable = false;
  }
  NativeFixedFunctionState fixed = command.fixed_function_state;
  const uint32_t blend = fixed.blend_controls[kNdR4FoldFrom];
  for (uint32_t& b : fixed.blend_controls) b = 0;
  fixed.blend_controls[0] = blend;
  fixed.color_write_mask = NativeColorWriteMaskForTarget(fixed.color_write_mask, kNdR4FoldFrom);
  nd_variant_override_ = kNdR4VariantReloc;
  const VkPipeline pipeline = GetOrCreatePipeline(*command.pipeline_state, fixed, primitive_type, target,
                                                  user_pointer_stride, primitive_restart_enable, false);
  nd_variant_override_ = 0;
  if (!pipeline) {
    ++s.c[kNdR4CPipeNotReady];
    s.pipe_failed = true;  // F1 from the next frame on (until the bits change)
    NdLog(fmt::format("nd-r4: ps41' pipeline failed f={} fmt={} depth={} mask={:#x}", s.frame,
                      uint32_t(target.color_formats[0]), uint32_t(target.depth_format),
                      target.color_write_mask));
  }
  return pipeline;
}

// BuildSharedConstantKey of ps41' (nd_r4_cmd_ == &command): the colour outputs P5 had (mask of
// P5's target, addresses of the command's own render targets for those bits; spec F11).
void Gta4NativeGraphicsSystem::NdR4SharedKey(const NativeCommand& command,
                                             NativeSharedConstantSemanticKey& shared_key) {
  const NdR4State& s = *nd_r4_;
  shared_key.color_output_mask = command.temporal_composite_mode == 1 ? 0 : s.p5_mask;
  for (uint32_t i = 0; i < kNativeColorOutputTargetCount; ++i)
    shared_key.color_output_info[i] = (shared_key.color_output_mask & (1u << i)) && command.pipeline_state
                                          ? command.pipeline_state->render_targets[i].address
                                          : 0;
}

// The shared constant block of `command` drawn into `target` (observe: no side effects), into
// `out` (sizeof(NativeSharedConstants) bytes, padding zeroed). relocated: with NdR4SharedKey.
bool Gta4NativeGraphicsSystem::NdR4SharedBytes(const NativeCommand& command,
                                               const NativeRenderingTarget& target, bool relocated,
                                               uint8_t* out) {
  if (!command.pipeline_state || !command.shader_state || !provider_ || !out) return false;
  NativeSharedConstantSemanticKey key{};
  bool compact = false;
  const NativeCommand* const saved = nd_r4_cmd_;
  nd_r4_cmd_ = relocated ? &command : nullptr;
  const bool ok = BuildSharedConstantKey(command, target, target.width, target.height, target.logical_width,
                                         target.logical_height, target.samples,
                                         REXCVAR_GET(gta4_quest_compact_shared_key), true, key, compact);
  nd_r4_cmd_ = saved;
  if (!ok) return false;
  alignas(NativeSharedConstants) unsigned char storage[sizeof(NativeSharedConstants)];
  std::memset(storage, 0, sizeof(storage));
  auto* block = new (storage) NativeSharedConstants{};
  FillNativeSharedConstants(key, command, target.width, target.height, target.logical_width,
                            target.logical_height, target.samples, *block);
  std::memcpy(out, storage, sizeof(storage));
  block->~NativeSharedConstants();
  return true;
}

// Draw path, a scope about to begin (attachments final, before vkCmdBeginRendering, outside any
// scope) while a fold frame waits after ps31. True: P11 folds ps41' (NdR4Ps41Draw after
// vkCmdBeginRendering). False: F1 was recorded here (or nothing was waiting).
bool Gta4NativeGraphicsSystem::NdR4AtScopeBegin(VkCommandBuffer command_buffer, const NativeCommand* command,
                                                const NativeRenderingTarget& target,
                                                const VkRenderingInfo& info, bool plain) {
  NdR4State& s = *nd_r4_;
  // R4: the proof needs every write into S between E1 and E2 (the G-buffer, P-2, ps41 on an
  // R4-refused frame) clipped to E1's eye areas - outside them S-start and C-start differ. A
  // scope attaching S with another treatment is counted (lost, logged): the gate cannot be taken
  // back once S has been written.
  if (s.rn_e1 && !s.rn_e2 && s.rn_s2 && info.pColorAttachments) [[unlikely]] {
    bool attaches_s = false;
    for (uint32_t i = 0; i < info.colorAttachmentCount; ++i)
      attaches_s |= info.pColorAttachments[i].imageView && info.pColorAttachments[i].imageView == s.rn_s2->resource.view;
    if (attaches_s) {
      const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
      if (t.kind != 1 || t.multiview || t.dead_skip || !NdR4SameRect(t.left_area, s.rn_treat.left_area) ||
          !NdR4SameRect(t.right_area, s.rn_treat.right_area)) {
        ++s.rn_cnt[kNdR4RnCScope];
        ++s.rn_cnt[kNdR4RnCLost];
        if (s.rn_cnt[kNdR4RnCScope] <= 4)
          NdLog(fmt::format("nd-r4: rename scope on S with another treatment f={} k{}{}{} [{}/{}] e1=[{}/{}]",
                            s.frame, t.kind, t.multiview ? " mv" : "", t.dead_skip ? " dead" : "",
                            NdR4RectText(t.left_area), NdR4RectText(t.right_area),
                            NdR4RectText(s.rn_treat.left_area), NdR4RectText(s.rn_treat.right_area)));
      }
    }
  }
  if (!s.fold_wait) return false;
  s.fold_wait = false;
  if (!s.live || s.stage != NdR4State::kSkipped) return false;
  NativeSurfaceImage* s12 = s.ps31_have ? s.ps31_target.color_surfaces[0] : nullptr;
  const auto refuse = [&](uint32_t why) {
    ++s.fold_fb[why < kNdR4FbCount ? why : 0];
#if REX_PLATFORM_ANDROID
    if(s.z247.pending){if(!s.z247.why)s.z247.why=100+why;s.z247.pending=false;}
#endif
    NdR4F1(command_buffer, s12);  // before P11 begins: ps41 first, as R4
    // TransitionRenderingTarget of P11 ran before F1: the same-layout attachment barrier it records
    // when gta4_native_skip_attachment_barriers is off is repeated after F1's writes.
    if (s.stage == NdR4State::kWritten && s12 && s12->layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
        !REXCVAR_GET(gta4_native_skip_attachment_barriers))
      NdLaBarrier(s.device->functions(), command_buffer, s12->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kNdLaColourAccess);
    return false;
  };
  const NativeRenderingTarget& p5 = s.ps41_target;
  // The scope is P11: only S12 at slot 0, with a depth-stencil of both aspects.
  constexpr VkImageAspectFlags kDs = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  const bool p11 = command && s12 && target.color_attachment_mask == 0x1u && target.color_surfaces[0] == s12 &&
                   target.color_views[0] == s12->resource.view && target.depth_stencil_attachment_active &&
                   target.depth_view && target.depth_surface && (target.depth_surface->aspect & kDs) == kDs &&
                   info.colorAttachmentCount == 1 && info.pDepthAttachment && info.pStencilAttachment;
  if (!p11) return refuse(kNdR4FbScope);
  if (!plain) return refuse(kNdR4FbPlain);
  // ps41' is the first colour WRITE of P11 only when c812 begins with LOAD: a T4 materialization
  // folded into a load-op CLEAR (quest_materialize_clear_mask), an uninitialized slot (CLEAR) or
  // DONT_CARE write before the draw, and F1 / the old path put the code before that write (it then
  // replaces the code). Checked after those rewrites (they precede this hook).
  if (!info.pColorAttachments || info.pColorAttachments[0].loadOp != VK_ATTACHMENT_LOAD_OP_LOAD ||
      info.pColorAttachments[0].resolveMode != VK_RESOLVE_MODE_NONE)
    return refuse(kNdR4FbLoad);
  // P5's shape (the same uv / derivatives, attachment format, FoveationFor status; 16.3:
  // guest_samples may differ - P5 is the G-buffer's guest-2x view, P11 guest 1x - when ps41's
  // effective pipeline sample mask is the same under both (guest, host) pairs, the only thing
  // guest_samples changes in a draw; nd_r4_plan_logic.h NdR4FoldShape).
  {
    const uint32_t sample_mask = s.ps41 ? s.ps41->fixed_function_state.sample_mask : 0u;
    const auto side = [sample_mask](const NativeRenderingTarget& x, uint32_t slot) {
      NdR4ShapeSide o;
      o.width = x.width;
      o.height = x.height;
      o.logical_width = x.logical_width;
      o.logical_height = x.logical_height;
      o.samples = uint32_t(x.samples);
      o.guest_samples = uint32_t(x.guest_samples);
      o.colour_format = uint32_t(x.color_formats[slot]);
      o.depth_format = uint32_t(x.depth_format);
      o.reflection = x.is_reflection;
      o.presenter = x.uses_presenter;
      o.temporal = x.temporal_shader || x.temporal_motion || x.temporal_reactive;
      o.jitter = x.temporal_jitter;
      const NativeSampleMaskSelection m =
          SelectNativePipelineSampleMask(sample_mask, uint32_t(x.guest_samples), uint32_t(x.samples));
      o.mask_ok = m.representable;
      o.host_mask = m.host_mask;
      return o;
    };
    const NdR4ShapeSide a = side(p5, kNdR4FoldFrom), b = side(target, 0);
    const NdR4ShapeVerdict v = NdR4FoldShape(s.ps41_have && s.ps41, a, b);
    if (v.why != kNdR4ShOk) {
      ++s.fold_shape[v.why < kNdR4ShCount ? v.why : 0];
      if (s.shape_logged < 2) {
        ++s.shape_logged;
        const auto text = [](const NdR4ShapeSide& x) {
          return fmt::format("{}x{}/{}x{} s{} g{} c{} d{} refl{} pres{} temp{} jit{} sm{}:{:#x}", x.width,
                             x.height, x.logical_width, x.logical_height, x.samples, x.guest_samples,
                             x.colour_format, x.depth_format, x.reflection ? 1 : 0, x.presenter ? 1 : 0,
                             x.temporal ? 1 : 0, x.jitter ? 1 : 0, x.mask_ok ? 1 : 0, x.host_mask);
        };
        NdLog(fmt::format("nd-r4: fold shape f={} why={} sm={:#x} p5=[{}] p11=[{}]", s.frame,
                          kNdR4ShapeNames[v.why < kNdR4ShCount ? v.why : 0], sample_mask, text(a), text(b)));
      }
      return refuse(kNdR4FbShape);
    }
    if (v.guest_ne) ++s.c[kNdR4CGuestNe];
  }
  // The same stereo treatment (window, kind) and rate-map status (checked, not assumed).
  const quest_stereo::ScopeTreatment tr = quest_stereo::GetScopeTreatment(command_buffer, info);
  if (tr.dead_skip || tr.multiview || tr.kind != 1 || !quest_stereo::SameScopeTreatment(tr, s.p5) ||
      tr.foveated != s.p5.foveated)
    return refuse(kNdR4FbTreat);
  // Inputs where P5 left them: A unchanged and read-only; I526 = the image of the open P7
  // deferral, still read-only (its clear is paid at 812).
  const bool inputs = s.a_tex && s.a_tex->resource.image == s.a_image &&
                      s.a_tex->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && s.ledger.open &&
                      s.p7.surface && s.p7.image == s.b_image && s.p7.surface->resource.image == s.b_image &&
                      s.p7.surface->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  if (!inputs) return refuse(kNdR4FbInputs);
  // C1a variants live: P5's module would have been the C1a one (not the registered stock one).
  if (nd_geom_live_) return refuse(kNdR4FbC1a);
  if (s.pipe_failed) return refuse(kNdR4FbPipe);
  // The target of the draw: P11's, with P5's write-mask nibble of slot 2 at slot 0.
  NativeRenderingTarget t = target;
  t.color_write_mask = NativeColorWriteMaskForTarget(p5.color_write_mask, kNdR4FoldFrom);
  // .rgb of S12 is untouched by ps41' only through the write mask (O1 of a fold frame
  // compares .a only, after P11 changed .rgb): exactly A, or F1.
  if (t.color_write_mask != 0x8u) return refuse(kNdR4FbMask);
  // The guard: the shared block of ps41 in P11 == the block built for P5.
#if REX_PLATFORM_ANDROID
if(s.z247.pending) [[unlikely]] {
    auto& z=s.z247;const auto* c=info.pColorAttachments;
    if(z.mode==8){z.why=88;return refuse(kNdR4FbInputs);}
    if((z.mode!=3&&z.mode!=4)||z.f!=s.frame||z.why||command!=s.p11_first||
       !s.p11z.Ready(s.device)||!cx247::Whole(tr)||!cx247::Full(info.renderArea)||info.layerCount!=1||info.viewMask||
       !s12||s12->resource.image!=s.rn_s||s12->layout!=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL||
       s12->resource.view!=c[0].imageView||c[0].storeOp!=VK_ATTACHMENT_STORE_OP_STORE||
       c[0].imageLayout!=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL||
       !info.pDepthAttachment->imageView||info.pDepthAttachment->imageView!=target.depth_view||
       info.pStencilAttachment->imageView!=target.depth_view||
       info.pDepthAttachment->resolveMode!=VK_RESOLVE_MODE_NONE||
       info.pStencilAttachment->resolveMode!=VK_RESOLVE_MODE_NONE||
       t.samples!=VK_SAMPLE_COUNT_1_BIT||t.color_formats[0]!=VK_FORMAT_R8G8B8A8_UNORM||
       t.depth_format!=VK_FORMAT_D32_SFLOAT_S8_UINT||t.width!=1440u||t.height!=1488u)return refuse(kNdR4FbInputs);
    if(z.ticket477){
      const auto& w=s.m252;
      if(!w.on || !w.valid || w.err || w.m!=z.mode || w.f!=z.f || w.slot!=z.slot || w.sub!=z.sub ||
         w.slot!=active_frame_slot_ || !submission_tracker_ || w.sub!=submission_tracker_->GetCurrentSubmission() ||
         Cx477AdmitV1(command_buffer,z.mode,w.f,w.slot,w.sub,z.ticket477)){
        z.why=125;return refuse(kNdR4FbInputs);
      }
    }
    z.admitted=true;
    s.fold_target=t;s.fold_armed=true;
    return true;
  }
#endif
  if (!s.shared_p5_ok) return refuse(kNdR4FbSnapshot);
  if (!NdR4SharedBytes(*s.ps41, t, true, s.shared_p11.data()) ||
      std::memcmp(s.shared_p11.data(), s.shared_p5.data(), s.shared_p5.size()) != 0) {
    ++s.c[kNdR4CSharedNe];
    if (s.c[kNdR4CSharedNe] <= 2) {
      size_t at = 0;
      while (at < s.shared_p5.size() && s.shared_p5[at] == s.shared_p11[at]) ++at;
      NdLog(fmt::format("nd-r4: shared_ne f={} first byte {:#x}", s.frame, at));
    }
    return refuse(kNdR4FbShared);
  }
  s.fold_target = t;
  s.fold_armed = true;
  return true;
}

// Right after vkCmdBeginRendering of P11 (and after R3 D3's handoff draw): ps41' re-recorded into
// P11's target (the V-phase path of D1, F12), as its first colour draw.
void Gta4NativeGraphicsSystem::NdR4Ps41Draw(VkCommandBuffer command_buffer) {
  NdR4State& s = *nd_r4_;
  if (!s.fold_armed) return;
  s.fold_armed = false;
  if (!s.ps41 || s.stage != NdR4State::kSkipped) return;
  const NativeRenderingTarget& t = s.fold_target;
  NdDrHooks saved;
  NdDrSuspendHooks(saved);
  nd_r4_cmd_ = s.ps41;
#if REX_PLATFORM_ANDROID
if(s.z247.pending) [[unlikely]] {
    auto& z=s.z247;
    const auto d252=cx252::Ns();
    const bool ok=z.f==s.frame&&z.admitted&&(z.mode==3||z.mode==4)&&s.p11z.Draw(s.device,command_buffer);
    nd_r4_cmd_=nullptr;
    NdDrRestoreHooks(saved);
    z.pending=false;
    s.m252.df+=cx252::Ns()-d252;

    if(!ok){s.f1_late=true;z.why=20;return;}
    z.drawn=true;s.stage=NdR4State::kWritten;s.path=3;++s.c[kNdR4CFold];
    return;
  }
#endif
  const NativeCommand& head = *s.ps41;
  bool recorded = false;
  if (head.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
  else if (head.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, head, t.width, t.height, t, recording_resources_);
  else if (head.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
  nd_r4_cmd_ = nullptr;
  NdDrRestoreHooks(saved);  // (resets native_draw_state_cache_ and ubo_bound_layout_: ps27 rebinds)
  if (!recorded) {
    // Inside P11 now: F1 at 812 (exact: P11's draws neither write .a nor read destination alpha).
    s.f1_late = true;
    NdLog(fmt::format("nd-r4: ps41' not recorded in P11 f={}: F1 at 812", s.frame));
    return;
  }
  s.stage = NdR4State::kWritten;
  s.path = 3;
  ++s.c[kNdR4CFold];
}

void Gta4NativeGraphicsSystem::NdR4Release() {
  nd_r4_frame_ = 0;
  nd_r4_owns_p4_ = false;
  nd_r4_comp4_ = false;
  nd_r4_cmd_ = nullptr;
  NdR4DestroyModules();
  if (!nd_r4_) return;
  NdR4State& s = *nd_r4_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (device) {
#if REX_PLATFORM_ANDROID
    s.p11z.Release(device);
#endif
    nd_dr::DestroyImage(device, s.zr);
    nd_dr::DestroyImage(device, s.c1);
    nd_dr::DestroyImage(device, s.d1);
    nd_dr::DestroyImage(device, s.s3);
  }
  if (s.o.buffer.buffer) DestroyNativeUploadBuffer(s.o.buffer);
  s.o.buffer = NativeUploadBuffer{};
  s.o.pending = s.o.building = false;
  s.ledger = NdR4P7Ledger{};
  s.p7 = NdR4State::P7{};
}
