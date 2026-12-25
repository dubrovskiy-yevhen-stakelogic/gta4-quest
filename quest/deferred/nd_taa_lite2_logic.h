// TAA LITE2 (gta4_quest_taa 4): the pure rules of the mode (std only, host-tested by
// quest/deferred/tests/nd_taa_lite2_tests.cpp; the renderer is nd_taa_lite2.inc and
// nd_taa.inc TaaAtCommand's "TAA LITE2" block).
//
// WHAT: RDR1's TAA LITE math (shaders/nd_taa_lite_math.glsl = the statements of mode 3's nd_taa_lite.comp, word for word
// the same SPIR-V for mode 3) as ONE fragment pass per eye on today's FULL-direct skeleton (the TAA DIRECT row: T4 into
// the private RGBA8 pair P, cxwin's complement seed, one scope per eye reading P and writing the eye image E):
//   * the DIRECT form (a staged frame): location 0 = this frame's history (a 2-layer RGBA8 NON-eye image, layer = eye),
//     location 1 = E (the twin view for the right eye), render area = the eye windows' union (cxwin::Matches) or the
//     whole eye; inside win[e] = (the RDR1 70 % area per axis) n (the eye's window) the LITE resolve, elsewhere in the
//     area a bit-exact passthrough P -> E (history weight 0). Any refusal after staging: TaaEyeRecover (P -> E) and
//     the fallback form.
//   * the FALLBACK form (unstaged frames: every 32nd whole-eye frame without TAIL, TAA DIRECT OFF, a guard block, a
//     refused direct check; a latched xr_hgate runs mode 3 for the launch instead, NdTaaLite2DownWhy): the same shader and history, location 1 = an RGBA8 apply EYE image, then a blit
//     apply -> the composite target over the LITE rectangle (as FULL V6's non-fused display + blit). Its failure refuses
//     that frame (refused[lite2_fb]) - never the old LITE pass.
// The area: never below 70 % per axis (as RDR1's LITE); LITE WIDE = 100 %.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "nd_taa_logic.h"

// ---- the area (>= 70 % per axis; ~51 % of the pixels) --------------------------------------------------
inline constexpr uint32_t kNdTaaLite2AreaMin = 70;
// The percent mode 4 runs: the LITE rule (prop > wide 100 > the cvar), clamped to [70, 100]; *clamped = the ask was
// below (counted area_clamped in the taa-lite2 line: a prop / cvar of 30..69 never shrinks LITE2).
inline uint32_t NdTaaLite2AreaPct(uint32_t area_cvar, int32_t area_prop, bool wide, bool* clamped = nullptr) {
  const uint32_t ask = NdTaaLiteAreaPct(area_cvar, area_prop, wide);
  const uint32_t pct = std::clamp(ask, kNdTaaLite2AreaMin, 100u);
  if (clamped) *clamped = pct != ask;
  return pct;
}
// The centred rectangle: RDR1's liteMargins (rounded down to 16 px) on a FLOORED margin - RDR's lround can round a
// margin up by half a pixel and leave the area < 70 % by one pixel on some sizes (the host test's adversarial sweep found
// them); at 1440 x 1488 both give 208 / 208 (1024 x 1072 = 71.1 % x 72.0 %, 51.2 % of the pixels).
inline NdTaaRect NdTaaLite2AreaRect(uint32_t width, uint32_t height, uint32_t pct) {
  const uint32_t p = std::clamp(pct, kNdTaaLite2AreaMin, 100u);
  const uint32_t mx = uint32_t((uint64_t(width) * (100u - p)) / 200u) & 0xFFF0u;
  const uint32_t my = uint32_t((uint64_t(height) * (100u - p)) / 200u) & 0xFFF0u;
  return {int32_t(mx), int32_t(my), int32_t(width - mx), int32_t(height - my)};
}

// ---- the push block (192 B: LITE's 144 + the cabin rows; nd_taa_lite2.comp) -----------------------------------------
inline constexpr uint32_t kNdTaaL2FlagCabin = 2048;  // nd_taa_lite2.comp kL2Cabin (S5; never set in this build)
struct NdTaaLite2Push {
  NdTaaLitePush lite;  // LITE's block; its pad (offset 140) = cab_inv_m (float bits)
  float cab[12];       // the vehicle-rigid rows (as lite.m)
};
static_assert(sizeof(NdTaaLite2Push) == 192, "nd_taa_lite2.comp push block");
static_assert(offsetof(NdTaaLitePush, pad) == 140, "cab_inv_m sits in LITE's pad");
inline constexpr uint32_t kNdTaaLite2PushBytes = uint32_t(sizeof(NdTaaLite2Push));
// From this eye's LITE push: no apply-out / stats flags (a fragment pass has neither); the cabin rows only with `cabin`.
inline NdTaaLite2Push NdTaaBuildLite2Push(const NdTaaLitePush& l, bool cabin = false, float cab_inv_m = 0.0f,
                                          const float* cab12 = nullptr) {
  NdTaaLite2Push p{};
  p.lite = l;
  p.lite.flags &= ~(kNdTaaLiteFlagApplyOut | kNdTaaLiteFlagStats | kNdTaaL2FlagCabin);
  p.lite.pad = 0;
  if (cabin && cab12) {
    p.lite.flags |= kNdTaaL2FlagCabin;
    std::memcpy(&p.lite.pad, &cab_inv_m, 4);
    std::memcpy(p.cab, cab12, sizeof(p.cab));
  }
  return p;
}
// the push limit is checked once (the device's maxPushConstantsSize); below 192 B mode 4 runs as mode 3 for the
// launch (logged), never a broken pipeline.
inline bool NdTaaLite2PushFits(uint32_t max_push_bytes) { return max_push_bytes >= kNdTaaLite2PushBytes; }
// the latched xr_hgate (debug.gta4.xr_hgate or the VR menu's PAIR DELIVERY EARLY PAIR + GATE, latched at the device's
// creation) cuts the tape at scope ends. FULL / V6 refuse their own scope under it and run the compute module; LITE2
// has a scope in BOTH forms (direct and fallback), so under the latch mode 4 runs as mode 3 (the old LITE compute pass:
// the same math, shaders/nd_taa_lite_math.glsl) for the launch.
enum : uint32_t { kNdTaaL2DownNone = 0, kNdTaaL2DownPush, kNdTaaL2DownHgate, kNdTaaL2DownCount };
inline constexpr const char* kNdTaaL2DownNames[kNdTaaL2DownCount] = {"none", "push", "hgate"};
inline uint32_t NdTaaLite2DownWhy(uint32_t mode, bool push_fits, bool hgate) {
  if (mode != kNdTaaLite2) return kNdTaaL2DownNone;
  if (!push_fits) return kNdTaaL2DownPush;
  if (hgate) return kNdTaaL2DownHgate;
  return kNdTaaL2DownNone;
}
inline uint32_t NdTaaLite2Mode(uint32_t mode, bool push_fits, bool hgate) {
  return NdTaaLite2DownWhy(mode, push_fits, hgate) != kNdTaaL2DownNone ? kNdTaaLite : mode;
}
// Q3S LITE2-CX (the Quest 3S profile): under CXFULL (debug.gta4.cxfull 1 / the Quest 3S launch profile) FULL's eye
// scope runs under the latched xr_hgate on a per-frame witness (CxFullPermitV1: the host gate has no cut left in
// this command buffer). LITE2 takes the same witness instead of running as mode 3 for the launch:
//   * the launch rule: the latch demotes mode 4 only without a CXFULL profile (NdTaaLite2HgateDown);
//   * the DIRECT form: staged on FULL's ticket (CxFullEyePermit first), resolved on its second check
//     (NdTaaLite2DirectHgate);
//   * the FALLBACK form (its own scope): only on a witness taken right at the pass (NdTaaLite2ScopeOk); without one
//     the frame is refused BEFORE anything is recorded (refused[lite2_fb], counted fb_deny; the history and the
//     views are kept: the next frame reprojects the last processed frame) - never a scope the gate cuts.
// Without the latch all three are the rules of taa-lite2, term for term.
inline bool NdTaaLite2HgateDown(bool hgate, bool cx_profile) { return hgate && !cx_profile; }
inline bool NdTaaLite2DirectHgate(bool hgate, bool cx_prof, bool cx_checked) { return hgate && !(cx_prof && cx_checked); }
inline bool NdTaaLite2ScopeOk(bool hgate, bool witness) { return !hgate || witness; }
// The park (the 3S profile's cx2_fault is sticky for the process; a pause menu denies the witness for as long as it
// lasts): a run of frames without a witness would be a run of frames without AA. After kNdTaaLite2CxPark such frames
// in a row mode 4 is PARKED = runs as mode 3 (the old LITE compute pass: no scope, its own history) while the witness
// is probed at each TAA command; kNdTaaLite2CxUnpark probes in a row with a witness bring mode 4 back. A single frame
// without a witness (a K2 census frame) stays a refused frame with its history kept.
inline constexpr uint32_t kNdTaaLite2CxPark = 3, kNdTaaLite2CxUnpark = 36;
struct NdTaaLite2CxParkState {
  uint32_t deny_streak = 0, ok_streak = 0;
  bool parked = false;
  uint64_t parks = 0, unparks = 0;
  // A geometry / warm-up refusal predicts a run longer than the usual
  // park threshold. Select compute before choosing resources, and keep
  // the normal unpark rule. Never switch families with T4 staged.
  bool TryCompute(bool automatic, bool staged, bool warming) {
    if (!automatic || staged || !warming || parked) return false;
    parked = true;
    deny_streak = ok_streak = 0;
    ++parks;
    return true;
  }
  // One TAA frame under the latch + the CXFULL profile; returns true when `parked` changed.
  bool Note(bool witness) {
    if (witness) {
      deny_streak = 0;
      if (parked && ++ok_streak >= kNdTaaLite2CxUnpark) {
        parked = false;
        ok_streak = 0;
        ++unparks;
        return true;
      }
    } else {
      ok_streak = 0;
      if (!parked && ++deny_streak >= kNdTaaLite2CxPark) {
        parked = true;
        deny_streak = 0;
        ++parks;
        return true;
      }
    }
    return false;
  }
};

// ---- T4 staging (graphics_system.cpp, the T4 begin): FULL's predicate split pure, mode 4 added ----------------------
struct NdTaaStageIn {
  // N1 / frame (common to both modes)
  bool pending = false, staged = false, n1_direct = false, tail_armed = false, t4_here = false, one_redirect = false,
       sample = false;
  bool debug = false, nf = false, hgate = false, ceil_dirty = false, tape = false;
  bool shell_ca = false, shell_size = false, rgba8 = false;
  uint32_t mode = 0;
  // FULL (mode 1) only - today's exact terms
  bool full_stats = false, full_ceil = false, fp16 = false, mask35 = false, fv_every = false, fv_neg = false,
       img1 = false, fv_frag_off = false, fv_opt = false;
  // LITE2 (mode 4) only
  bool l2_ok = false;         // the LITE2 objects are usable (not failed for the launch)
  bool l2_frag_off = false;   // a direct scope drew nothing earlier: direct off for the launch
  bool l2_blocked = false;    // the LITE2 direct guard is cooling off / parked / fault / hang
};
inline bool NdTaaStageCommon(const NdTaaStageIn& in) {
  return in.pending && !in.staged && in.n1_direct && in.tail_armed && in.t4_here && in.one_redirect && !in.sample &&
         !in.debug && !in.nf && !in.hgate && !in.ceil_dirty && !in.tape && in.shell_ca && in.shell_size && in.rgba8;
}
inline bool NdTaaStageFull(const NdTaaStageIn& in) {
  return in.mode == kNdTaaOn && !in.full_stats && !in.full_ceil && !in.fp16 && in.mask35 && !in.fv_every &&
         !in.fv_neg && in.img1 && !in.fv_frag_off && !in.fv_opt;
}
inline bool NdTaaStageLite2(const NdTaaStageIn& in) {
  return in.mode == kNdTaaLite2 && in.l2_ok && !in.l2_frag_off && !in.l2_blocked;
}
// Stage T4 into P this frame (FULL: exactly today's terms; LITE2: the common terms + its own).
inline bool NdTaaStageWanted(const NdTaaStageIn& in) {
  return NdTaaStageCommon(in) && (NdTaaStageFull(in) || NdTaaStageLite2(in));
}

// ---- the direct form's decision at TaaAtCommand (a staged frame; any refusal = TaaEyeRecover + the fallback) ---------
enum : uint32_t {
  kNdTaaL2DRNone = 0, kNdTaaL2DRFragOff, kNdTaaL2DRGuard, kNdTaaL2DRCtrl, kNdTaaL2DRDebug, kNdTaaL2DRHgate,
  kNdTaaL2DRNfg, kNdTaaL2DRPost, kNdTaaL2DREyes, kNdTaaL2DRTarget, kNdTaaL2DRArea, kNdTaaL2DRPipe, kNdTaaL2DRCount
};
inline constexpr const char* kNdTaaL2DRNames[kNdTaaL2DRCount] = {
    "none", "frag_off", "guard", "ctrl", "debug", "hgate", "nfg", "post", "eyes", "target", "area", "pipe"};
struct NdTaaL2DirectIn {
  bool frag_off = false;    // a direct scope drew nothing earlier this launch
  bool guard = false;       // the LITE2 guard blocks the direct form
  bool ctrl = false;        // TAA DIRECT request 2 (the negative cost control: copy back, stock path)
  bool debug = false;       // gta4_quest_taa_debug != 0 (the fallback handles the debug bits)
  bool hgate = false, nfg = false, post_hint = false;
  bool eyes2 = false;       // both eyes (twins) this frame
  bool target_ok = false;   // x == E, RGBA8, COLOR_ATTACHMENT, P's size
  bool area_ok = false;     // NdTaaLite2AreaOk
  bool pipe_ok = false;     // the LITE2 objects / this frame's sets
};
inline uint32_t NdTaaL2DirectWhy(const NdTaaL2DirectIn& in) {
  if (in.frag_off) return kNdTaaL2DRFragOff;
  if (in.guard) return kNdTaaL2DRGuard;
  if (in.ctrl) return kNdTaaL2DRCtrl;
  if (in.debug) return kNdTaaL2DRDebug;
  if (in.hgate) return kNdTaaL2DRHgate;
  if (in.nfg) return kNdTaaL2DRNfg;
  if (in.post_hint) return kNdTaaL2DRPost;
  if (!in.eyes2) return kNdTaaL2DREyes;
  if (!in.target_ok) return kNdTaaL2DRTarget;
  if (!in.area_ok) return kNdTaaL2DRArea;
  if (!in.pipe_ok) return kNdTaaL2DRPipe;
  return kNdTaaL2DRNone;
}
// The direct form's render area: the eye windows' union on windowed frames (cxwin::Matches requires exactly this),
// the whole eye otherwise.
inline NdTaaRect NdTaaLite2DirectArea(bool windowed, const NdTaaRect& left, const NdTaaRect& right, uint32_t w,
                                      uint32_t h) {
  const NdTaaRect full{0, 0, int32_t(w), int32_t(h)};
  if (!windowed) return full;
  const NdTaaRect u = NdTaaClamp(NdTaaUnion(left, right), w, h);
  return u.Empty() ? full : u;
}
// The staged shape matches the area: a cxwin-recorded stage only on a windowed frame whose plan matches the area (the
// caller passes cxwin::Matches); a whole stage only on a whole-eye frame whose area is the whole eye (E is written over
// the area only: anything else would leave stale E texels).
inline bool NdTaaLite2AreaOk(bool windowed, bool crop_recorded, bool crop_matches, const NdTaaRect& area, uint32_t w,
                             uint32_t h) {
  if (crop_recorded) return windowed && crop_matches;
  return !windowed && area == NdTaaRect{0, 0, int32_t(w), int32_t(h)};
}

// ---- the history invariant ----------------------------------------------------------------------------
// The shader reads the history only inside this eye's window (HistoryInside: win_min / win_max with a 2 px inset). The
// slot it reads was written over the previous record's pass rectangle (weight 0 outside that frame's window); texels
// outside it hold an older frame. So a window not inside the read slot's written rectangle resets the eye (reason mode).
inline bool NdTaaRectContains(const NdTaaRect& outer, const NdTaaRect& inner) {
  if (inner.Empty()) return true;
  return inner.x0 >= outer.x0 && inner.y0 >= outer.y0 && inner.x1 <= outer.x1 && inner.y1 <= outer.y1;
}
inline bool NdTaaLite2HistoryCovered(const NdTaaRect& written, const NdTaaRect& window) {
  return NdTaaRectContains(written, window);
}
// The reset reason after the shared rules: none stays none only while the read slot covers the window.
inline uint32_t NdTaaLite2Reason(uint32_t reason, const NdTaaRect& written, const NdTaaRect& window) {
  return reason == kNdTaaResetNone && !NdTaaLite2HistoryCovered(written, window) ? kNdTaaResetMode : reason;
}

// ---- frame outcome --------------------------------------------------------------------------------------------------
// SHARPEN AUTO / N1F2NoteTaaWrite: the direct form always wrote E (its resolve or the passthrough); the fallback only
// when it blitted (NdTaaLiteApply: some eye kept its history, or debug bit 4; bit 16 = no apply).
inline bool NdTaaLite2Applied(bool direct, bool fallback_apply) { return direct || fallback_apply; }

// ---- the end of a LITE2 frame: what it does to the views / the slots (TaaAtCommand finish()) ------------------------
// A FALLBACK scope that drew nothing (refused[lite2_fb]) used to commit its incomplete slot and then invalidate both
// eyes' views, so the next frames restarted from weight 0 (LITE b = clamp((n - 1) / 2): ~2 frames of aliasing = a
// visible edge blink). Nothing of that frame reached the target (no blit), the read slot / written[read] / both views
// are untouched by it - so it commits NOTHING (Keep): no view update, no slot Advance, written[out] = empty. The next
// frame reads the last processed frame at age 2 (= LITE's maxGap 2, tune.max_age: reprojected); a second refusal in a
// row = age 3 > maxGap = reset age. Not kept: a frame that created the history images (fresh: both slots were cleared
// to weight 0, the read slot no longer holds that frame) and the DIRECT form's failure (refused[frag], unchanged:
// commit, then both views invalid).
enum : uint32_t { kNdTaaL2EndCommit = 0, kNdTaaL2EndKeep = 1, kNdTaaL2EndInvalidate = 2 };
inline uint32_t NdTaaLite2End(bool drew, bool direct, bool fresh) {
  if (drew) return kNdTaaL2EndCommit;
  return direct || fresh ? kNdTaaL2EndInvalidate : kNdTaaL2EndKeep;
}

// ---- site table: which mode-specific code paths a mode evaluates ---------------------------------
inline bool NdTaaM53Evaluated(uint32_t mode) { return NdTaaIsLite(mode); }               // s.direct: mode 3 only
inline bool NdTaaCxrectApplies(uint32_t mode) { return NdTaaFamily(mode) == 1; }         // FULL's area memory
inline bool NdTaaLegacyTripFeeds(uint32_t mode) { return NdTaaFamily(mode) == 1; }      // NdTaaTrip: FULL samples
inline bool NdTaaFullGuardFeeds(uint32_t family) { return family == 1; }                 // NdTaaFullGuard
inline bool NdTaaLite2GuardFeeds(uint32_t family, bool direct_sample) { return family == 3 && direct_sample; }
inline bool NdTaaFamilySwitchResets(uint32_t family, uint32_t family_prev) {
  return family != family_prev && family && family_prev;
}

// ---- the LITE2 direct guard (NdTaaFullGuard's policy; a block = the fallback form, not TAA off) ----------
struct NdTaaL2GuardStep {
  bool armed = false, rearmed = false;
};
inline NdTaaL2GuardStep NdTaaLite2GuardFrameStart(NdTaaFullGuard& g, uint32_t family, uint32_t family_prev,
                                                  uint64_t now_ns) {
  NdTaaL2GuardStep r;
  if (family == 3 && family_prev != 3) {
    g.Arm();
    r.armed = true;
  }
  if (family == 3) r.rearmed = g.Poll(now_ns);
  return r;
}
// (the per-frame trip rule for a new GPU pass). The direct form's guard only moves frames to the fallback form, and the
// fallback runs the SAME fragment shader: a hang of the shader itself would never stop. So, as FULL (nd_taa.inc: "FULL
// off for this launch"):
//   * a guard Hang (one direct sample > hang_ns, 1 s) = mode 4 OFF for the launch (TAA off, refused[tripped]);
//   * a guard Fault (repeated hard trips) = mode 4 OFF until TAA leaves mode 4 (the guard re-arms on the switch back);
//   * a fallback (or failed-direct) sample > hang_ns = the same launch latch (NdTaaLite2FallbackHang: the fallback form
//     has no guard of its own; never a slow trip). The renderer calls NdTaaLite2HardNote below, which also feeds the
//     fallback's > 100 ms samples into the guard's hard / fault rule.
inline bool NdTaaLite2FallbackHang(uint32_t family, bool direct_sample, uint64_t ns, uint64_t hang_ns) {
  return family == 3 && !direct_sample && ns > hang_ns;
}
// The hang latch alone would leave a fallback at 0.5 - 0.9 s per frame running for ever (1 - 2 fps), and a > 1 s direct
// sample that completed while the guard cooled off was ignored (Note returns early when blocked). NdTaaLite2HardNote
// judges the LITE2 samples Note does not judge in full (the renderer, nd_taa.inc's sample hook, family 3 only - FULL's
// guard and samples never come here):
//   * fallback = true: a fallback-form (or failed-direct) sample, under the direct form's HARD rule:
//       - > hang_ns (1 s) = hang_off, the launch latch (as before: mode 4 OFF for the launch, NdTaaLite2Blocks);
//       - > hard_ns (100 ms) = a hard trip into the same guard's hard ring: fault_hard (3) of them in fault_window_ns
//         (120 s) = guard Fault = mode 4 OFF until TAA leaves mode 4 (NdTaaLite2Blocks). While the guard runs the trip is
//         the direct form's (Note's hard path: the direct form cools off; the direct form's gap allowance last_sample_ns
//         kept); while it cools off / is parked the trip is only counted (the fallback is what runs then) - so a fallback
//         that keeps taking > 100 ms per frame faults after 3 frames. Never the slow rule, never the median;
//   * fallback = false: a direct sample that completed while the guard is blocked (Note ignored it): the hang rule only
//     (> hang_ns = hang_off), so a > 1 s pass is never lost to a cool-off.
// Returns what happened (kNdTaaL2Hard*). Nothing once mode 4 is off for the launch (hang_off / guard hang) or in fault.
enum : uint32_t { kNdTaaL2HardNone = 0, kNdTaaL2HardTrip, kNdTaaL2HardFault, kNdTaaL2HardHang };
inline uint32_t NdTaaLite2HardNote(NdTaaFullGuard& g, bool& hang_off, bool fallback, uint64_t ns, uint64_t now_ns) {
  if (hang_off || g.state == kNdTaaFgHang) return kNdTaaL2HardNone;
  if (ns > g.hang_ns) {
    hang_off = true;
    return kNdTaaL2HardHang;
  }
  if (!fallback || ns <= g.hard_ns || g.state == kNdTaaFgFault) return kNdTaaL2HardNone;
  if (g.state == kNdTaaFgRun) {
    const uint64_t last = g.last_sample_ns;
    g.Note(ns, false, now_ns);  // (ns > hard_ns: Note's hard path - a hard trip, cool-off or fault)
    g.last_sample_ns = last;
    return g.state == kNdTaaFgFault ? kNdTaaL2HardFault : kNdTaaL2HardTrip;
  }
  // cool / parked: the hard trip is counted (Note's bookkeeping), the cool-off runs on
  g.kind = kNdTaaTripHard;
  ++g.trips_hard;
  g.hard_at[g.hard_pos] = now_ns;
  g.hard_pos = (g.hard_pos + 1) % NdTaaFullGuard::kHardRing;
  if (g.hard_n < NdTaaFullGuard::kHardRing) ++g.hard_n;
  g.trip_ns = ns;
  g.trip_limit_ns = g.hard_ns;
  g.trip_at_ns = now_ns;
  if (g.HardInWindow(now_ns) >= std::min(g.fault_hard, NdTaaFullGuard::kHardRing)) {
    g.state = kNdTaaFgFault;
    g.resume_at_ns = 0;
    return kNdTaaL2HardFault;
  }
  return kNdTaaL2HardTrip;
}
inline bool NdTaaLite2Blocks(uint32_t mode, uint32_t guard_state, bool hang_off) {
  return mode == kNdTaaLite2 && (hang_off || guard_state == kNdTaaFgHang || guard_state == kNdTaaFgFault);
}
