// EXACT-R0-RENAME . Pure rules of gta4_quest_rr (default 0 = off):
//   bit 1  R0 (the depth resolve d0 -> texture 13, 1280^2 D32S8 sun atlas) by an image rename instead of a copy:
//          PlanResolveSwap's depth branch (RrFrameGate, RrPairGate, the dead-rule scan RrDeadStep), the view
//          rotation RrRotate (each object always owns the views of the image it holds), the tripwire RrTrip.
//   bit 2  T4: on A2 night frames a full depth + stencil clear of d0 is not recorded when d0's image provably holds
//          exactly that clear already (RrTag: the last recorded full clear's values, the same surface / image /
//          lifetime / descriptor, the depth and stencil writer serials and the materialized serial unchanged since,
//          and no recorded command touched d0's EDRAM range - c14 shares d0's EDRAM base - since).
// std only, every function inline. Included at global scope (tests/rr_test.cpp) and inside namespace
// rex::graphics::gta4_native (via rr.inc). RR_MUTANT (tests only) selects a negative control.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

#ifndef RR_MUTANT
#define RR_MUTANT 0
#endif

namespace quest_rr {

inline constexpr uint32_t kRrRename = 1u;
inline constexpr uint32_t kRrT4 = 2u;
inline constexpr uint32_t kRrKnown = kRrRename | kRrT4;
// gta4_quest_rr_neg (never in fps runs)
inline constexpr uint32_t kRrNegClear13 = 1u;  // after a rename 13's new image is cleared to depth 0.5: oracles DIFF
inline constexpr uint32_t kRrNegDead = 2u;     // the depth dead rule sees every clear as partial: no rename
inline constexpr uint32_t kRrNegT4 = 4u;       // T4 ignores the writer / materialized / owner serials (weak: see doc)
// the two sensitivity controls of T4: an UNCLAIMED depth 0.5 write into d0's image on a T4 frame ...
inline constexpr uint32_t kRrNegPoisonHeld = 8u;   // ... after a hold decision: T4 keeps holding, the A2 sample DIFFs
inline constexpr uint32_t kRrNegPoisonBump = 16u;  // ... before the decision + a depth serial bump: T4 must miss, PASS
inline constexpr uint32_t kRrNegKnown = 31u;

// Vulkan values used here (the renderer passes the real ones; the tests the same literals).
inline constexpr uint32_t kVkAspectDepth = 0x2u, kVkAspectStencil = 0x4u;
inline constexpr uint32_t kVkUsageInputAttachment = 0x80u;

// ------------------------------------------------------------------------------------------- refusals --
enum Reason : uint8_t {
  kOk = 0,
  kRjOff,         // bit 1 not latched / tripped
  kRjVerdict,     // the frame's T-hold record does not promise a recorded R0 (kRedraw, or kNight without an A2 hold)
  kRjDropper,     // another R0 dropper is on (shadow_interval != 1, S1 / S2-A, split, shskip, lazy, diag)
  kRjCmd,         // parameters / exponent / level / slice / rect / point / MSAA view: not a whole identity copy
  kRjTexture,     // texture: aspect, reflection, mips, samples, dimension, packed depth source, retiring, no view
  kRjStencilView, // texture has a packed_stencil_view, or a live packed-depth alias reads 13 (its lazily created
                  // packed_stencil_view would stay on 13's old image after the rename)
  kRjUsage,       // texture and surface image usage differ (the create infos must be equal)
  kRjSurface,     // surface missing / not D|S / multisampled / reflection / no sampled view / released
  kRjFormat,      // format / size / logical size differ
  kRjOwner,       // the surface is not its own placement owner, never written, or depth not initialized
  kRjDead,        // the dead rule: the first later touch of d0 is not a full depth + stencil clear of d0
  kRjTwice,       // the surface or texture already has a planned swap this frame
  kRjView,        // the texture's attachment view could not be created
  kRjLifetime,    // lifetime counter exhausted / slot allocation failed
  kRjNotR0,       // not SH1's remembered chain (source = the remembered d0, destination = the remembered 13): the
                  // rename is scoped to R0 (the eye depth copies X2 etc. have stereo twins and later readers)
  kRjCount
};
inline constexpr const char* kReasonNames[kRjCount] = {"ok",     "off",   "verdict", "dropper", "cmd",
                                                       "tex",    "stview", "usage",  "surf",    "fmt",
                                                       "owner",  "dead",  "twice",   "view",    "life",
                                                       "notr0"};
// The dead-rule walk after R0 looks at most this many commands (the post-R0 clear is the next command on the
// headset, P-S0 `r0_clear=cmd`); no full clear within it: refused (dead).
inline constexpr size_t kRrDeadWalk = 64;

// T-hold record verdicts (quest_thold::Verdict values; m28_thold.h).
inline constexpr uint8_t kVerdictHold = 1, kVerdictRedraw = 2, kVerdictNight = 3;

// The frame facts known before PrepareFrameTextures (RrPlanDepth). A planned rename is executed by
// FinalizePlannedResolveSwaps even when R0 was dropped, so it may be planned only on a frame whose R0 is certainly
// recorded: the part executes a T-hold record (TholdExecute) whose verdict draws the window (kRedraw) or keeps the
// night chain (kNight) while A2 does not predict a hold (A2 refuses a hold on an R0 with a planned rename anyway:
// N3NightWhy::kRename), and no other mechanism can drop R0.
struct FrameFacts {
  bool bit = false;          // bit 1 latched and not tripped
  bool thold_on = false;     // gta4_quest_thold != 0 and T-hold state exists
  bool has_record = false;   // TholdBeforePrepare's record (slots.frame.has or m.live)
  uint8_t verdict = 0;       // that record's verdict
  bool a2_predict_hold = false;  // thold_night_noswap_ (an A2 hold is predicted)
  uint32_t shadow_interval = 1;
  bool shadow_held = false;  // gta4_quest_shadow_held != 0 (S1 / S2-A drop window commands)
  bool m53 = false;          // Split / probes on
  bool shskip = false;       // the audit shskip arm
  bool lazy = false;         // gta4_native_lazy_resolves (never drops a planned swap; refused anyway)
  bool diagnostic = false;   // a diagnostic frame (shadow_interval forced 1, other record paths)
};
inline Reason RrFrameGate(const FrameFacts& f) {
  if (!f.bit) return kRjOff;
  const bool redraw = f.verdict == kVerdictRedraw;
#if RR_MUTANT == 1
  const bool night = f.verdict == kVerdictNight;  // mutant: the A2 hold prediction is ignored
#else
  const bool night = f.verdict == kVerdictNight && !f.a2_predict_hold;
#endif
#if RR_MUTANT == 2
  if (!f.has_record || !(redraw || night || f.verdict == kVerdictHold)) return kRjVerdict;  // mutant: kHold admitted
#else
  if (!f.thold_on || !f.has_record || !(redraw || night)) return kRjVerdict;
#endif
#if RR_MUTANT == 3
  if (f.shadow_held || f.m53 || f.shskip || f.lazy || f.diagnostic) return kRjDropper;  // mutant: interval ignored
#else
  if (f.shadow_interval != 1 || f.shadow_held || f.m53 || f.shskip || f.lazy || f.diagnostic) return kRjDropper;
#endif
  return kOk;
}

// The texture / surface pair (PlanResolveSwap's depth branch).
struct PairFacts {
  // command
  bool params = false, exponent = false, level_or_slice = false;  // any set: refuse
  bool full_rect = true, point0 = true, msaa_view = false;
  // texture 13
  uint32_t tex_aspect = 0;
  bool tex_reflection = false, tex_mips1 = true, tex_1x = true, tex_2d = true, tex_packed_depth = false;
  bool tex_retiring = false, tex_view = true, tex_identity = true, tex_stencil_view = false;
  bool tex_packed_alias = false;  // a live packed_alias_generations_ entry whose packed_depth_source is 13 (F5)
  uint32_t tex_usage = 0;
  uint32_t tex_format = 0, tex_w = 0, tex_h = 0, tex_lw = 0, tex_lh = 0;
  // surface d0
  bool surf = false;
  uint32_t surf_aspect = 0;
  bool surf_1x = true, surf_reflection = false, surf_sampled_view = true, surf_att_view = true, surf_released = false;
  uint32_t surf_usage = 0;
  uint32_t surf_format = 0, surf_w = 0, surf_h = 0, surf_lw = 0, surf_lh = 0;
  bool own_owner = true;     // FindPlacementOwner(source, depth) is null or the surface itself
  bool ever_written = true;
  bool depth_init = true;    // aspect_content.Has(DEPTH)
};
inline Reason RrPairGate(const PairFacts& p) {
  constexpr uint32_t ds = kVkAspectDepth | kVkAspectStencil;
  if (p.params || p.exponent || p.level_or_slice || !p.full_rect || !p.point0 || p.msaa_view) return kRjCmd;
  if (p.tex_aspect != ds || p.tex_reflection || !p.tex_mips1 || !p.tex_1x || !p.tex_2d || p.tex_packed_depth ||
      p.tex_retiring || !p.tex_view || !p.tex_identity)
    return kRjTexture;
#if RR_MUTANT != 4
  if (p.tex_stencil_view) return kRjStencilView;
#endif
#if RR_MUTANT != 18
  if (p.tex_packed_alias) return kRjStencilView;  // (RefreshPackedDepthAliases runs after the plan)
#endif
  if (!p.surf || p.surf_aspect != ds || !p.surf_1x || p.surf_reflection || !p.surf_sampled_view || !p.surf_att_view ||
      p.surf_released)
    return kRjSurface;
#if RR_MUTANT == 5
  if ((p.tex_usage & ~kVkUsageInputAttachment) != (p.surf_usage & ~kVkUsageInputAttachment)) return kRjUsage;
#else
  if (p.tex_usage != p.surf_usage) return kRjUsage;  // (INPUT_ATTACHMENT too: the allocation pool keys on usage)
#endif
  if (p.tex_format != p.surf_format || p.tex_w != p.surf_w || p.tex_h != p.surf_h || p.tex_lw != p.surf_lw ||
      p.tex_lh != p.surf_lh)
    return kRjFormat;
#if RR_MUTANT == 6
  if (!p.ever_written || !p.depth_init) return kRjOwner;  // mutant: another placement owner admitted
#else
  if (!p.own_owner || !p.ever_written || !p.depth_init) return kRjOwner;
#endif
  return kOk;
}

// ClearCommand flags (graphics_system.cpp RecordClear): bits 0..3 colour targets, 0x10 depth, 0x20 stencil.
inline bool RrFullDsClear(uint32_t flags, int32_t left, int32_t top, int32_t right, int32_t bottom,
                          uint32_t logical_w, uint32_t logical_h, bool has_stencil) {
  if (!(flags & 0x10u)) return false;
  if (has_stencil && !(flags & 0x20u)) return false;
#if RR_MUTANT == 7
  (void)left, (void)top, (void)right, (void)bottom, (void)logical_w, (void)logical_h;
  return true;  // mutant: a partial clear counts as full
#else
  return left <= 0 && top <= 0 && right >= int32_t(logical_w) && bottom >= int32_t(logical_h);
#endif
}

// The dead rule, one scan point after R0 (the same compact scan points as the colour rule: every kClear, every
// resolve, every target change). The caller classifies the command against d0 conservatively: a release of d0's
// handle, a resolve whose source aliases d0 (same memory, same EDRAM base + size, or d0's placement key), a target
// binding (depth or colour) that aliases d0, or nothing.
enum class Touch : uint8_t { kNone, kRelease, kResolveSource, kBind };
struct ScanCmd {
  Touch touch = Touch::kNone;
  bool clear = false;          // the command is a kClear
  bool full_ds_of_d0 = false;  // RrFullDsClear over d0's logical size, depth_stencil descriptor == d0's descriptor
  bool colour_alias = false;   // a colour target of the command aliases d0 (c14 is bound with d0)
};
enum class Scan : uint8_t { kContinue, kDead, kReject };
inline Scan RrDeadStep(const ScanCmd& c, bool neg_dead) {
  switch (c.touch) {
    case Touch::kNone: return Scan::kContinue;
#if RR_MUTANT == 8
    case Touch::kRelease: return Scan::kContinue;  // mutant: a release of d0 is no touch
#else
    case Touch::kRelease: return Scan::kReject;
#endif
#if RR_MUTANT == 9
    case Touch::kResolveSource: return Scan::kContinue;  // mutant: a resolve of d0 (a read) is no touch
#else
    case Touch::kResolveSource: return Scan::kReject;
#endif
    case Touch::kBind:
      break;
  }
  if (neg_dead) return Scan::kReject;  // gta4_quest_rr_neg 2: the refusal path stays live
#if RR_MUTANT == 10
  if (c.clear && c.full_ds_of_d0) return Scan::kDead;  // mutant: a colour alias in the clear is ignored
#else
  if (c.clear && c.full_ds_of_d0 && !c.colour_alias) return Scan::kDead;
#endif
  return Scan::kReject;
}
// The whole scan over a list of classified commands (host model of PlanResolveSwap's loop): dead only when the first
// touch is the full clear.
template <typename Get>
inline bool RrDeadScan(size_t count, Get get, bool neg_dead) {
  for (size_t i = 0; i < count && i < kRrDeadWalk; ++i) {
    const Scan s = RrDeadStep(get(i), neg_dead);
    if (s == Scan::kDead) return true;
    if (s == Scan::kReject) return false;
  }
  return false;  // no full clear within the walk / before the frame ends: d0 would keep the texture's old image
}

// ------------------------------------------------------------------------------------- view rotation --
// Before: the surface holds image A with its D|S attachment view aA and DEPTH sampled view sA; the texture holds B
// with its sampled (DEPTH) view sB; `held` is B's D|S attachment view kept by the surface's rename state.
// After: the surface holds B (attachment aB = old held, sampled sB), the texture holds A (sampled sA), held = aA.
// Images, memories, layouts and lifetimes are exchanged as in the colour swap.
template <typename H>
struct Views {
  H surf_image{}, surf_att{}, surf_smp{};
  H tex_image{}, tex_view{};
  H held{};
};
template <typename H>
inline void RrRotate(Views<H>& v) {
  std::swap(v.surf_image, v.tex_image);
  const H a_att = v.surf_att, a_smp = v.surf_smp, b_smp = v.tex_view, b_att = v.held;
#if RR_MUTANT == 11
  v.surf_att = a_att;  // mutant: the surface keeps A's attachment view
  v.held = b_att;
#else
  v.surf_att = b_att;
  v.held = a_att;
#endif
#if RR_MUTANT == 12
  v.tex_view = b_smp;  // mutant: the texture keeps B's view (the colour path's resource.view swap alone would give
  v.surf_smp = a_smp;  // the texture A's ATTACHMENT view)
#else
  v.tex_view = a_smp;
  v.surf_smp = b_smp;
#endif
}

// The held attachment view belongs to one texture image: (texture object, image, descriptor lifetime) at the time it
// was made / rotated in. Anything else: retire it (destroyed once its last submission completed) and make a new one.
struct HeldKey {
  const void* texture = nullptr;
  uint64_t image = 0;
  uint64_t lifetime = 0;
  bool operator==(const HeldKey&) const = default;
};
inline bool RrHeldValid(bool has_view, const HeldKey& stored, const HeldKey& now) {
#if RR_MUTANT == 13
  return has_view && stored.texture == now.texture;  // mutant: the image / lifetime are not compared
#else
  return has_view && stored == now && now.image != 0;
#endif
}

// The held view's key after a rename. ExecuteResolveSwap calls RrRotateViews after the resource swap but BEFORE it
// swaps the descriptor lifetimes (std::swap(surface.swap_descriptor_lifetime, texture.descriptor_lifetime)), so the
// lifetime the texture will hold - the one the next RrPlanDepth compares - is the surface's swap lifetime of that
// moment. Keying by the texture's pre-swap lifetime retired and re-created the view on every renamed frame.
inline HeldKey RrHeldKeyAfterRename(const void* texture, uint64_t texture_image_now, uint64_t texture_lifetime_now,
                                    uint64_t surface_swap_lifetime_now) {
#if RR_MUTANT == 19
  (void)surface_swap_lifetime_now;
  return HeldKey{texture, texture_image_now, texture_lifetime_now};  // mutant: the pre-swap lifetime (the F3 bug)
#else
  (void)texture_lifetime_now;
  return HeldKey{texture, texture_image_now, surface_swap_lifetime_now};
#endif
}

// ------------------------------------------------------------------------------------------- tripwire --
// A planned rename whose R0 never reached RecordResolve is undone at FinalizePlannedResolveSwaps (the texture keeps
// its image = what a dropped R0 leaves) and trips bit 1 until the cvar changes; so does a recorded touch of d0
// between a rename and its full clear (dead_bad).
struct Trip {
  bool tripped = false;
  uint32_t cvar_at_trip = 0;
  uint64_t unexec = 0, dead_bad = 0, oracle = 0, trips = 0;  // (oracle: an O-RR DIFF)
};
enum class TripWhy : uint8_t { kUnexec, kDeadBad, kOracle };
inline void RrTripNote(Trip& t, TripWhy why, uint32_t cvar) {
  if (why == TripWhy::kUnexec) ++t.unexec;
  else if (why == TripWhy::kDeadBad) ++t.dead_bad;
  else ++t.oracle;
#if RR_MUTANT != 14
  if (!t.tripped) ++t.trips;
  t.tripped = true;
  t.cvar_at_trip = cvar;
#endif
}
// The latch: bits that run this frame. A trip holds bit 1 off until the cvar changes.
inline uint32_t RrLatchBits(Trip& t, uint32_t cvar) {
  if (t.tripped && cvar != t.cvar_at_trip) t.tripped = false;
  uint32_t bits = cvar & kRrKnown;
  if (t.tripped) bits &= ~kRrRename;
  return bits;
}

// ------------------------------------------------------------------------------------------------- T4 --
// The content tag of d0: what the last recorded full D+S clear left. A clear with the same values over the same
// image is a no-op while nothing wrote the image since: the depth / stencil writer serials (every claim - draws,
// clears, resolve-clears, SH1(c) drops, the rename - takes a new globally unique serial) and the materialized serial
// are unchanged, d0 is still the placement owner of its key with the same owner serial (an alias that claimed the
// key - e.g. through a command the RrObserve hook does not see - changes the owner), the surface object / lifetime /
// VkImage / descriptor are the same, and no observed command bound or resolved anything aliasing d0's EDRAM range
// (`touched`, the c14 rule).
struct ClearFacts {
  const void* surface = nullptr;
  uint64_t lifetime = 0, image = 0;
  uint64_t depth_serial = 0, stencil_serial = 0, materialized = 0;
  uint64_t owner_serial = 0;  // the placement owner's serial when d0 owns its key with current content, else 0
  uint64_t descriptor = 0;    // hash of the depth_stencil descriptor
  uint64_t depth_bits = 0;    // (all 64 bits of the clear's double)
  uint32_t stencil = 0;
  bool full_ds = false;       // RrFullDsClear with stencil, no colour flag
};
struct Tag {
  bool valid = false;
  ClearFacts at{};          // facts right AFTER the tagging clear's claims (its own serials)
};
inline void RrTagSet(Tag& t, const ClearFacts& after_claim) {
  t.valid = after_claim.full_ds && after_claim.image != 0 && after_claim.owner_serial != 0;
  t.at = after_claim;
}
inline void RrTagTouch(Tag& t) { t.valid = false; }
// `now` (the clear about to be processed; facts BEFORE any claim of it) is the same full clear of the same untouched
// image.
inline bool RrTagMatch(const Tag& t, const ClearFacts& now, bool neg_serials) {
  if (!t.valid || !now.full_ds) return false;
  if (now.surface != t.at.surface || now.lifetime != t.at.lifetime || now.image != t.at.image ||
      now.descriptor != t.at.descriptor)
    return false;
#if RR_MUTANT == 15
  (void)neg_serials;  // mutant: the serials are never compared
#else
  if (!neg_serials && (now.depth_serial != t.at.depth_serial || now.stencil_serial != t.at.stencil_serial ||
                       now.materialized != t.at.materialized))
    return false;
#endif
#if RR_MUTANT != 20
  if (!neg_serials && (now.owner_serial == 0 || now.owner_serial != t.at.owner_serial)) return false;
#endif
#if RR_MUTANT == 16
  return now.depth_bits == t.at.depth_bits;  // mutant: the stencil value is not compared
#else
  return now.depth_bits == t.at.depth_bits && now.stencil == t.at.stencil;
#endif
}

// The frame gate of T4: bit 2, A2 latched, an A2 night frame (thold_night_hold_), SH1 observes the frame (its d0 and
// the touch hook), repeated-clear skipping allowed (not a diagnostic / fire frame), and no mechanism with an
// UNCLAIMED writer of d0's image or a dropper on: S1 / S2-A (gta4_quest_shadow_held, sh_held_on_), the split / rdump
// / merge probe, the shskip arm.
struct T4Frame {
  bool bit = false, a2 = false, night_hold = false, sht_frame = false, skip_allowed = false;
  bool dropper = false;
};
inline bool RrT4FrameOn(const T4Frame& f) {
#if RR_MUTANT == 17
  return f.bit && f.a2 && f.sht_frame && f.skip_allowed && !f.dropper;  // mutant: day frames too
#elif RR_MUTANT == 21
  return f.bit && f.a2 && f.night_hold && f.sht_frame && f.skip_allowed;  // mutant: droppers ignored (F6)
#else
  return f.bit && f.a2 && f.night_hold && f.sht_frame && f.skip_allowed && !f.dropper;
#endif
}

// T4 decides at the head of the record loop's clear - after the drops and RrObserve, BEFORE target resolution, the
// scope open, the depth-clear fold (gta4_native_fold_depth_clears: loadOp CLEAR) and the implicit / explicit claims.
// A held clear opens no scope, claims nothing and records no GPU work (the old placement inside the repeated-clear
// block ran after the scope-open claims had bumped d0's serials: it could never match, and a match would still have
// left the folded loadOp CLEAR). Every clear of SH1's remembered d0 on a T4 frame gets one why.
enum class T4Why : uint8_t {
  kHold = 0,  // not recorded
  kNoTag,     // no valid tag (first clear after a touch / a frame SH1 did not observe / a recorded clear re-tags)
  kColour,    // the clear binds a colour target (its scope could materialize / clear one: not a pure d0 no-op)
  kDebt,      // a R3 debt is open (a debt payment could write d0 after the hold)
  kPending,   // SH1(c) holds a pending d0 clear (its repair writes d0 later)
  kMiss,      // the facts differ from the tag (serials, owner, image, values, partial)
  kCount
};
inline constexpr const char* kT4WhyNames[size_t(T4Why::kCount)] = {"hold", "notag", "colour", "debt", "pending",
                                                                  "miss"};
struct T4Gates {
  bool colour_bound = false;  // any render_targets[] handle in the clear's pipeline state
  bool r3_debt = false;       // g_nd_r3_debts.open
  bool sht_pending = false;   // nd_sht_->pc.pending
};
inline T4Why RrT4Decide(const Tag& t, const ClearFacts& now, const T4Gates& g, bool neg_serials) {
  if (!t.valid) return T4Why::kNoTag;
#if RR_MUTANT != 22
  if (g.colour_bound) return T4Why::kColour;
#endif
  if (g.r3_debt) return T4Why::kDebt;
  if (g.sht_pending) return T4Why::kPending;
  return RrTagMatch(t, now, neg_serials) ? T4Why::kHold : T4Why::kMiss;
}

// ------------------------------------------------------------------------------------- O-RR --
// The rename's own device oracle (gta4_quest_rr_oracle N: every N-th recorded rename is a sample). Capture 1, in
// RrRecord right before the rename barrier: the DEPTH aspect of d0's image at R0 = exactly what the old kCopy (DEPTH
// aspect only) would have written into 13. Capture 2, before the first recorded reader of 13 after the post-R0 clear
// (SB; else the next resolve, R1): the DEPTH aspect of the image behind the view 13's draws were prepared with
// (rr_view, the plan's rr_image). Equal bit for bit = the renamed 13 is what the copy would have produced, after the
// post-R0 clear and every command up to SB. rr_neg 1 (13 cleared to 0.5 after the rename) must DIFF.
inline bool RrOrrDue(uint64_t& counter, uint32_t every) {
  if (!every) return false;
  return counter++ % every == 0;
}
struct OrrDiff {
  uint64_t px = 0, diff = 0;
  uint32_t first_x = 0, first_y = 0;
  uint32_t got = 0, want = 0;
};
// a / b: w x h texels of 4 bytes (row pitch `pitch` bytes); `mask` = the compared bits (D32F: all; D24: 0x00FFFFFF).
inline OrrDiff RrOrrCompare(const uint8_t* a, const uint8_t* b, uint32_t w, uint32_t h, size_t pitch, uint32_t mask) {
  OrrDiff d;
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      uint32_t va = 0, vb = 0;
      for (uint32_t k = 0; k < 4; ++k) {
        va |= uint32_t(a[y * pitch + x * 4u + k]) << (8u * k);
        vb |= uint32_t(b[y * pitch + x * 4u + k]) << (8u * k);
      }
      ++d.px;
#if RR_MUTANT == 23
      if (y + 1 == h) continue;  // mutant: the last row is never compared
#endif
      if ((va & mask) != (vb & mask)) {
        if (!d.diff) d.first_x = x, d.first_y = y, d.got = vb, d.want = va;
        ++d.diff;
      }
    }
  }
  return d;
}
// The verdict of one sample: a negative sample (rr_neg 1) must differ.
enum class OrrVerdict : uint8_t { kExact, kDiff, kNegOk, kBlind };
inline OrrVerdict RrOrrVerdict(bool neg, uint64_t diff) {
#if RR_MUTANT == 24
  (void)neg;
  return diff ? OrrVerdict::kDiff : OrrVerdict::kExact;  // mutant: negative samples judged as positive ones
#else
  if (neg) return diff ? OrrVerdict::kNegOk : OrrVerdict::kBlind;
  return diff ? OrrVerdict::kDiff : OrrVerdict::kExact;
#endif
}
inline constexpr const char* kOrrVerdictNames[4] = {"EXACT", "DIFF", "NEG_OK", "BLIND"};

}  // namespace quest_rr
