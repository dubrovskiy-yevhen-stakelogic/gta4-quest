// N2 "Depth / stencil ownership": the pure part.
//   * the bits of gta4_quest_n2 and the latch's refusals (N2Latch);
//   * N2-MAT: the per-frame gate over the readers of the packed alias 806 (N2MatDecide), the warm / dual-write rule
//     (N2MatWarm, N2MatLegacy), the decode models the host test checks (P1's RGBA8.b vs MAT's R8 byte, ndStencilGates),
//     the early-out model (806's packed_source_image_lifetime = 0 on every MAT write);
//   * N2-P2: the plan predicate over the frame's commands (N2P2Plan) - built as a DRY RUN only (counts what the lazy P2
//     would rename; the live rename is not built, see section 8e "as built");
//   * N2-CLR: the cross-frame known-clear rule (N2ClrDecide), the window rule of R3 5.3 C3;
//   * the oracle verdicts (N2Verdict: PASS / FAIL / VACUOUS / CONTROL_OK / CONTROL_BLIND) and the control classes;
//   * small text helpers of the GTA4NFG n2 line.
//
// N2 default: 5 = HDR | MAT; gta4_quest_n2 = 0 leaves every frame as before N2 (one cvar read per present; every hook
// one byte / pointer test). Bits (section):
//   1   MAT: P1' writes the stencil byte snapshot MAT (R8), the readers of 806 sample MAT's {R,R,R,R} view in 806's
//       slot (prepared_texture_views_); the legacy P1 runs only on whole-eye / not-yet-warm / outside-frame calls;
//       no rename before X6-MAT PASSed (N2X6Judge), MAT twinned like 806, a restored 806's stale window rewritten
//       before its first reader (N2StaleFixAt)
//   2   P2 lazy -- DRY RUN: the plan predicate is counted (p2[...] on the line); the live rename is NOT BUILT (refused
//       "not_built"): it moves R4's P7 payment and needs O-P2-draw (section 8e "as built"). Track G step 4 G4-A: the
//       reader gate widened from "sun family at stage 0" to N2P2ReaderGate (sun + light families at their albedo stage
//       through a POINT / CLAMP sampler; the refused readers' PS hashes on the line as p2_other=);
//       gta4_quest_n2_p2_live (default 0) is read and printed - the live path is G4-B, bit 2 stays the dry run
//   4   HDR: R3 C2 = gta4_quest_clear_materialize + gta4_quest_nd_loads bit 1 (P13 -> the HDR scope's load-op CLEAR)
//   8   CLR: R3 C3 = the G-buffer colour LOAD -> CLEAR(V) of a cross-frame known full clear (built in N2: R3 had only
//       the dry-run)
//   16  X2 copy-on-write -- NOT BUILT (census-gated: x2_clean_frames >= 50 % of ghost frames)
//   32  variant B -- research, NOT BUILT
//   64  oracle sampling (with gta4_quest_n2_oracle N): O-MAT-img / periphery / legacy against the continuous shadow
//       S806 of today's 806, O-CLR
//   128 negative controls (with gta4_quest_n2_neg <id>; never in fps runs)
//
// Pure header: std + the pure deferred headers. Included at global scope (host test quest/nfg/tests/n2_plan_test.cpp)
// and inside namespace rex::graphics::gta4_native (graphics_system.cpp via quest/nfg/n2_cvars.inc). Every function is
// inline.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "../deferred/nd_d5_logic.h"
#include "../deferred/nd_gmem_probe_logic.h"
#include "../deferred/nd_r3_chain_plan.h"  // NdR3ImageTrack (I526 through the planned swaps)

// Mutants (negative controls of the host tests): -DM56_MUTANT=<n> (quest/m56/tests/run_m56_tests.sh).
#ifndef M56_MUTANT
#define M56_MUTANT 0
#endif
// Mutants (P2): -DM57_MUTANT=<n> (quest/m57/tests/run_m57_tests.sh).
#ifndef M57_MUTANT
#define M57_MUTANT 0
#endif

namespace quest_n2 {

// ---- bits ----------------------------------------------------------------------------------------------------------
inline constexpr uint32_t kN2Mat = 1u;
inline constexpr uint32_t kN2P2 = 2u;
inline constexpr uint32_t kN2Hdr = 4u;
inline constexpr uint32_t kN2Clr = 8u;
inline constexpr uint32_t kN2X2 = 16u;
inline constexpr uint32_t kN2VarB = 32u;
inline constexpr uint32_t kN2Oracle = 64u;
inline constexpr uint32_t kN2Neg = 128u;
inline constexpr uint32_t kN2Known = 0xFFu;
// Built live (P2 runs its plan as a dry run whenever requested; its live bit is refused "not_built").
inline constexpr uint32_t kN2Built = kN2Mat | kN2Hdr | kN2Clr | kN2Oracle | kN2Neg;
// The bits that change what the GPU runs (the trip guards them; no timestamps -> refused).
inline constexpr uint32_t kN2Work = kN2Mat | kN2P2 | kN2Hdr | kN2Clr | kN2X2 | kN2VarB;

inline std::string N2BitsText(uint32_t bits) {
  static constexpr std::pair<uint32_t, const char*> kNames[] = {
      {kN2Mat, "mat"}, {kN2P2, "p2"},     {kN2Hdr, "hdr"},       {kN2Clr, "clr"},
      {kN2X2, "x2"},   {kN2VarB, "varb"}, {kN2Oracle, "oracle"}, {kN2Neg, "neg"}};
  if (!bits) return "0";
  std::string s;
  for (const auto& [b, n] : kNames) {
    if (!(bits & b)) continue;
    if (!s.empty()) s += '|';
    s += n;
  }
  return s;
}

// ---- the latch (once per present) ------------------------------------------------------------------------------------
enum N2Refuse : uint8_t {
  kRfCeiling = 0,  // debug.gta4.nfg_ceiling != 0 (a ceiling arm is a wrong picture on purpose: no n2 beside it)
  kRfNoTs,         // no frame timestamps on the queue (no GPU-changing bit without its trip)
  kRfNotBuilt,     // P2 live, X2, variant B
  kRfTrip,         // the n2 trip dropped the bits until the cvar changes
  kRfFailed,       // MAT latched off: an O-MAT FAIL, a P1' recording failure on a renamed frame, MAT image failure
  kRfD5,           // MAT: gta4_quest_nd_chain bit 16 (D5) or its debt (c) open (both own P1 / 806)
  kRfBackend,      // MAT: not the paged indexed descriptor backend (the rename needs prepared_texture_views_)
  kRfShaders,      // MAT: n2_shaders_spv.h placeholder (no module)
  kRfLoads,        // CLR: the nd_r3 latch will be inactive this frame (gta4_quest_nd_loads 0, no HDR bit, no R3
                   // dry-run / oracle): the known-clear table (NdR3State) does not exist - nothing to feed
  kRfCount
};
inline constexpr const char* kRefuseNames[kRfCount] = {"ceiling", "no_ts",   "not_built", "trip",   "failed",
                                                       "d5",      "backend", "shaders",   "loads"};

struct N2LatchIn {
  uint32_t cvar = 0;
  uint32_t ceiling = 0;      // debug.gta4.nfg_ceiling as latched (want)
  bool timestamps = true;    // N0's NfgTripInit (only asked while a work bit is requested)
  uint32_t tripped = 0;      // bits the trip dropped
  uint32_t failed = 0;       // bits latched off (MAT)
  bool d5 = false;           // nd_chain bit 16 or debt (c) open
  bool paged = true;         // the paged indexed descriptor backend
  bool shaders = true;       // kN2ShadersSpvValid
  // nd_r3 (NdR3Latch) will be active this frame: gta4_quest_nd_loads | R3 dry-run | R3 oracle (the HDR bit turns it
  // on by itself). CLR's feed sites dereference nd_r3_; without it CLR is refused kRfLoads.
  bool r3_active = true;
};
struct N2LatchOut {
  uint32_t bits = 0;
  std::array<uint32_t, kRfCount> refused{};  // per reason: the bits it refused
  // P2's dry-run plan runs while bit 2 is requested (whatever the live refusal): count only.
  bool p2_dry = false;
};
inline N2LatchOut N2Latch(const N2LatchIn& in) {
  N2LatchOut o;
  uint32_t b = in.cvar & kN2Known;
  if (!b) return o;
  const auto refuse = [&](uint32_t mask, N2Refuse why) {
    const uint32_t r = b & mask;
    if (!r) return;
    o.refused[why] |= r;
    b &= ~r;
  };
  if (in.ceiling) {
    refuse(kN2Known, kRfCeiling);
    return o;
  }
  o.p2_dry = (b & kN2P2) != 0;
  refuse(kN2Known & ~kN2Built, kRfNotBuilt);
  if (!in.timestamps) refuse(kN2Work, kRfNoTs);
  refuse(in.tripped, kRfTrip);
  refuse(in.failed & (kN2Mat | kN2Clr), kRfFailed);  // (an O-MAT / O-CLR FAIL, MAT's own failures)
  if (in.d5) refuse(kN2Mat, kRfD5);
  if (!in.paged) refuse(kN2Mat, kRfBackend);
  if (!in.shaders) refuse(kN2Mat, kRfShaders);
  // CLR feeds and reads NdR3State's known-clear table; HDR itself turns nd_r3 on (C2 is an nd_loads bit)
  if (!in.r3_active && !(b & kN2Hdr)) refuse(kN2Clr, kRfLoads);
  // oracle / controls alone do nothing (they sample the live parts)
  if (!(b & (kN2Mat | kN2Hdr | kN2Clr))) b &= ~(kN2Oracle | kN2Neg);
  o.bits = b;
  return o;
}

// ---- N2-MAT: the per-frame gate  --------------------------------------------------------
// One draw binding a packed-alias generation of the frame (any used stage).
struct N2MatReader {
  uint64_t alias = 0;          // the alias generation it binds
  uint64_t ps_hash = 0;
  uint32_t stage_mask = 0;     // the used stages binding the alias
  bool proven = false;         // NdD5Proven (every module source of the shader reads only .z at the CTAB stage)
  bool sampler_nearest = false;  // NEAREST min / mag / mip, no aniso / compare / border
};
struct N2MatFrame {
  bool bit = false;
  bool old_path = false;      // an R3 old-path / diagnostic frame (the legacy path, as D5)
  uint32_t aliases = 0;       // distinct packed aliases bound this frame
  bool swizzle_ok = false;    // the alias' fetch swizzle is 0x60A (B = raw[0] = stencil)
  bool source_ok = false;     // k_24_8 / k_24_8_FLOAT, D32S8 2D one mip 1x of the alias' extent, alias RGBA8
  bool image_ok = false;      // MAT exists for this alias (created / not failed)
  bool warm = false;          // MAT's periphery equals 806's (a recorded whole-eye MAT write since creation / legacy)
  // MAT is twinned like 806: when 806 has a right-eye twin (layered or a separate image), MAT has one of the same
  // kind; else both eyes' replays would write one image (refused kImage)
  bool twin_ok = true;
  // the stereo layer creates an eye image's twin lazily, at its first barrier / scope inside a recorded stereo frame
  // (stereo_tape.cpp TwinLocked; RightEye returns null before). A fresh MAT therefore has no twin until P1' wrote it
  // in-frame once, and refusing P1' until it had one never let it get one. twin_pending (N2TwinCheck kPending): MAT
  // has no twin yet and has not been written in-frame since its creation -> kTwin, a dual-write state like warming
  // (P1' and the legacy P1 both write, the readers stay on 806) whose first in-frame P1' call twins MAT.
  bool twin_pending = false;
  // X6-MAT (the fragment decode probe, once per process) has PASSed with its control CONTROL_OK: the readers' sampler,
  // Bias and RelaxedPrecision decode R8 {R,R,R,R} .z bit-identical to RGBA8 .b (no live rename before the device
  // proof; P1' and the legacy P1 both run meanwhile - kNoX6 is a dual-write state like warming)
  bool x6_ok = true;
};
enum class N2MatWhy : uint8_t {
  kLive = 0,     // readers renamed to MAT, P1' writes MAT, legacy P1 only on dual calls
  kWarming,      // P1' and P1 both write (dual), readers stay on 806 until a whole-eye write warms MAT
  kOff,
  kOldPath,
  kNoAlias,      // no reader of a packed alias this frame
  kTwoAliases,
  kSwizzle,
  kSource,
  kShader,       // a reader's PS is not in the proven 9-set / its modules are not proven
  kStage,        // the alias is bound at another stage than the family's CTAB stage (or at two)
  kSampler,
  kImage,        // MAT could not be created / is not twinned like 806
  kNoX6,         // X6-MAT has not PASSed yet (pending / not run): P1' and P1 both write, the readers stay on 806
  kTwin,         // MAT's right-eye twin is not created yet (N2TwinCheck kPending): dual write, the first in-frame P1'
                 // call twins it
  kCount
};
inline constexpr const char* kMatWhyNames[size_t(N2MatWhy::kCount)] = {
    "live", "warming", "off", "old_path", "no_alias", "two_aliases", "swizzle", "source", "shader", "stage",
    "sampler", "image", "no_x6", "twin"};

// The stereo twin of an N2 eye image (MAT, the shadow S806) against the image it stands for (806). Kinds as
// N2TwinKind: 0 none (mono, or an eye image not yet written in a stereo frame), 1 layered, 2 a separate twin.
// kOk: the same kind. kPending: no twin yet and the image has not been written inside a recorded stereo frame (the
// stereo layer twins an eye image lazily, at its first in-frame barrier / scope) - write it in-frame first. kBad:
// different kinds after an in-frame write (not an eye image for the stereo layer, or a layered / separate mismatch).
enum class N2TwinState : uint8_t { kOk = 0, kPending, kBad };
inline N2TwinState N2TwinCheck(uint32_t reference_kind, uint32_t kind, bool written_in_frame) {
  if (kind == reference_kind) return N2TwinState::kOk;
  if (kind == 0 && !written_in_frame) return N2TwinState::kPending;
  return N2TwinState::kBad;
}
struct N2MatDecision {
  N2MatWhy why = N2MatWhy::kOff;
  bool rename = false;   // readers sample MAT (live)
  bool p1prime = false;  // P1' writes MAT on this frame's calls
  uint32_t first_bad = UINT32_MAX;
};
inline N2MatDecision N2MatDecide(const N2MatFrame& f, const std::vector<N2MatReader>& readers) {
  N2MatDecision d;
  const auto out = [&](N2MatWhy why, uint32_t bad = UINT32_MAX) {
    d.why = why;
    d.first_bad = bad;
    d.rename = why == N2MatWhy::kLive;
    d.p1prime = why == N2MatWhy::kLive || why == N2MatWhy::kWarming || why == N2MatWhy::kNoX6 ||
                why == N2MatWhy::kTwin;
    return d;
  };
  if (!f.bit) return out(N2MatWhy::kOff);
  if (f.old_path) return out(N2MatWhy::kOldPath);
  if (readers.empty() || !f.aliases) return out(N2MatWhy::kNoAlias);
  if (f.aliases > 1) return out(N2MatWhy::kTwoAliases);
  if (!f.swizzle_ok) return out(N2MatWhy::kSwizzle);
  if (!f.source_ok) return out(N2MatWhy::kSource);
  for (uint32_t i = 0; i < readers.size(); ++i) {
    const N2MatReader& r = readers[i];
    const quest_nd_d5::NdD5Family* fam = quest_nd_d5::NdD5FamilyOf(r.ps_hash);
    if (!fam || !r.proven) return out(N2MatWhy::kShader, i);
    if (r.stage_mask != (1u << fam->stage)) return out(N2MatWhy::kStage, i);
    if (!r.sampler_nearest) return out(N2MatWhy::kSampler, i);
  }
  if (!f.image_ok) return out(N2MatWhy::kImage);
  if (!f.twin_ok) return out(f.twin_pending ? N2MatWhy::kTwin : N2MatWhy::kImage);
  if (!f.warm) return out(N2MatWhy::kWarming);
  return out(f.x6_ok ? N2MatWhy::kLive : N2MatWhy::kNoX6);
}

// P1' writes MAT exactly when P1's early-out predicate on MAT's own stamps says "changed" (every call: in-frame,
// whole-eye, the prepare-time refresh outside the stereo frame). Once MAT is in sync with 806 its stamps evolve as
// today's 806 stamps would, so P1' writes exactly when and where today's P1 writes (the same window clamp, the same
// left-only prepare-time quirk) and MAT equals today's 806 texel for texel.
// The legacy P1 also runs on this call: always while MAT is not live (warming: 806 exactly as today, its own stamps
// decide), and on a live frame only where P1' wrote a whole image (a whole-eye in-frame call, or the prepare-time
// refresh: whole_call) - then 806's stamps are reset so it writes the same content and its periphery stays today's.
inline bool N2MatLegacy(bool live, bool mat_wrote, bool whole_call) { return !live || (mat_wrote && whole_call); }

// A frame that does not rename (refused / warming / MAT off) after live frames: 806's stamps were reset (lifetime 0)
// by the skipped legacy writes, so its prepare-time call would rewrite the left image whole where today's P1
// early-outs (a left-periphery difference). 806's stamps take MAT's (which equal today's while MAT was live): the
// prepare-time call then early-outs as today's, and the frame's resolve into 805 (readers of 806 always follow it)
// rewrites the window the live frames skipped. `none` is the stamp value of "reset".
template <typename Stamp>
inline bool N2Restore806(Stamp& alias_stamp, const Stamp& mat_stamp, const Stamp& none) {
  if (!(alias_stamp == none) || mat_stamp == none) return false;
  alias_stamp = mat_stamp;
  return true;
}

// The restored 806's WINDOW is still stale: the live frames skipped its windowed legacy writes, so its window holds the
// content of its last whole write while today's holds the last P1 write. The stamps alone do not fix that: an in-frame
// call whose source is unchanged would early-out on the restored stamps. Before the frame's first 806 reader the window
// must be today's again - at the frame's first in-frame P1 call on the alias, or, when the plan shows a reader before
// any in-frame refresh of the alias (no resolve into its source before it, or none at all), at the frame start
// (N2FrameStart records one in-frame P1). At that point:
//   * `changed` (the source's stamps differ from 806's): today's P1 writes here too -> the legacy P1 as today (kNormal);
//   * unchanged and today's window holds the version its stamps name - its last write was an IN-FRAME call (both eyes'
//     windows; `last_in_frame`) -> a forced window write of the unchanged source gives today's bytes (kForce);
//   * unchanged but today's last write was the prepare-time refresh (left image only: the right window is older than
//     the stamps) -> no exact fix exists (kInexact): counted, MAT latched off, logged.
enum class N2StaleFix : uint8_t { kNone = 0, kNormal, kForce, kInexact };
inline N2StaleFix N2StaleFixAt(bool stale, bool changed, bool last_in_frame) {
  if (!stale) return N2StaleFix::kNone;
  if (changed) return N2StaleFix::kNormal;
  return last_in_frame ? N2StaleFix::kForce : N2StaleFix::kInexact;
}

// MAT's sync state. warm = MAT equals 806 everywhere (both eyes, window and periphery) and their stamps agree: set
// after an in-frame whole-eye call on which P1' and the legacy P1 both wrote (while warming 806 runs exactly as
// today); cleared by MAT's (re)creation and by any frame whose readers read the legacy 806 while the bit is on (a
// refused / legacy frame: 806 alone is written there).
struct N2MatWarm {
  bool warm = false;
  void Created() { warm = false; }
  void LegacyFrame() { warm = false; }
  void WholeWrite() { warm = true; }
};

// The plan's cooling rule: MAT cools on a frame whose readers read 806 alone (no P1') AND on a kTwin frame. A MAT can
// warm while RightEye answers null for both images (frames the stereo layer does not record, debug.gta4.stereo 0:
// kinds 0 / 0, or MAT created during such a stretch: kTwin with whole mono writes); its first windowed in-frame P1'
// call in a stereo frame then creates a fresh twin that is UNDEFINED outside the window. Live must follow a whole-eye
// dual write made after the twin existed, so a kTwin frame never keeps `warm` (its own whole stereo write, if any,
// warms MAT again at the frame end: the twin is created at that write's barrier).
inline bool N2MatCools(const N2MatDecision& d) { return !d.p1prime || d.why == N2MatWhy::kTwin; }

// P1''s write decision on one call: P1's early-out on MAT's own stamps (`up_to_date`), except on a kTwin frame's call
// inside a recorded stereo frame (`stereo_frame` = in-frame and NdEyeWindowFrame bits != 0) while MAT has not been
// written in one: a prepare-time write earlier in the frame leaves MAT's stamps up to date, the in-frame call would
// early-out, nothing would touch MAT in-frame and the stereo layer would never twin it (kTwin for as long as the
// prepare-time call comes first). The forced write rewrites the window from the unchanged source: the left eye's
// bytes stay the same, the right twin gets its first write.
inline bool N2MatWrites(bool up_to_date, N2MatWhy why, bool stereo_frame, bool stereo_written) {
  return !up_to_date || (why == N2MatWhy::kTwin && stereo_frame && !stereo_written);
}

// ---- decode models (host test; X6-MAT's host part) --------------------------------------------------
// The byte UNORM8 stores for a float in [0, 1] (round to nearest even of x * 255, as the Vulkan spec's float ->
// normalized conversion; ties do not occur for s / 255).
inline uint8_t N2Unorm8(float x) {
  const float c = std::min(std::max(x, 0.0f), 1.0f) * 255.0f;
  return uint8_t(std::nearbyint(c));
}
// P1 (packed_depth_alias_ps.glsl): the B channel under swizzle 0x60A is raw[0] = float(s) / 255.0.
inline uint8_t N2P1StoredB(uint32_t s) { return N2Unorm8(float(s & 255u) / 255.0f); }
// P1' (n2_mat_ps.glsl): R = float(s) / 255.0 (after the control's damage).
inline uint8_t N2MatStored(uint32_t s, uint32_t neg = 0) {
  s &= 255u;
  if (neg == 1) s ^= 0x80u;
  else if (neg == 2) s ^= 0x08u;
  else if (neg == 3 && s == 3u) s = 2u;
  return N2Unorm8(float(s) / 255.0f);
}
// The readers' decode (nd_light.glsl ndStencilGates on the sampled .z = code / 255): st = 255 * z, the gate
// (st >= 128), low7 = st - 128 * gate against 7.9 (ps6 < / ps5, ps9 >=) and ps0's |st - 3| < 0.1.
// Bits: 1 gate, 2 low7 >= 7.9, 4 |st - 3| < 0.1.
inline uint32_t N2StencilGates(float z) {
  const float st = 255.0f * z;
  const float gate = st >= 128.0f ? 1.0f : 0.0f;
  const float low7 = gate * -128.0f + st;
  uint32_t g = 0;
  if (gate != 0.0f) g |= 1u;
  if (low7 >= 7.9f) g |= 2u;
  if (0.1f > std::fabs(st + -3.0f)) g |= 4u;
  return g;
}
// The swizzle-0x60A channel component P1 writes into B (the guest fetch swizzle: 3 bits per channel).
inline uint32_t N2SwizzleComponent(uint32_t swizzle, uint32_t channel) { return (swizzle >> (3u * channel)) & 7u; }
inline constexpr uint32_t kN2Swizzle = 0x60Au;

// ---- N2-P2 (dry run): the plan predicate  ---------------------------------------------
enum class N2P2Why : uint8_t {
  kWould = 0,   // every gate holds: the lazy P2 would rename 807 -> RT0's image for H1 stage 0
  kOff,
  kNoP2,        // no RT0 -> 807 resolve after the G-buffer (by handle)
  kIdentity,    // not exp 0 / clears / not the eye extent (D4's byte identity predicate, the parts the records carry)
  kNoReader,    // nothing reads 807 this frame (P2 is simply dead: counted apart)
  kReader,      // a reader of 807 the gate does not allow (N2P2ReaderGate: sun / light family at its albedo stage through
                // a POINT / CLAMP sampler; ps41 excluded and counted) - its PS hash goes to N2P2Plan::other
  kTouched,     // RT0's holder is attached / cleared / resolved with a clear / 807 resolved again before the last reader
  kR4,          // R4's 0x20 skip (ps41 not recorded) not planned for the frame
  kAlign,       // vrs_win_align off (debug.gta4.vrs_win_align)
  kCount
};
inline constexpr const char* kP2WhyNames[size_t(N2P2Why::kCount)] = {
    "would", "off", "no_p2", "identity", "no_reader", "reader", "touched", "r4", "align"};
// Why one 807 reader is not allowed (Track G step 4 G4-A): not a sun / light family PS (fam), 807 bound at another
// stage than the family's albedo stage or at more than one (stage), the sampler is not POINT / CLAMP (smp). A handoff
// (texture -> surface copy) sourcing 807 after P2 (handoff: it would copy the stale 807 - no rename covers a copy;
// its PS is 0), a draw / handoff reading 807 before P2 in the frame (pre: it reads the previous frame's 807, which a
// lazy P2 leaves stale; a frame-stable pattern [A], so the frame that has one is refused).
enum class N2P2Other : uint8_t { kFamily = 0, kStage, kSampler, kHandoff, kPre, kCount };
inline constexpr const char* kP2OtherNames[size_t(N2P2Other::kCount)] = {"fam", "stage", "smp", "handoff", "pre"};
inline constexpr uint32_t kN2P2OtherMax = 4;  // distinct (PS, why) a plan records
struct N2P2OtherPs {
  uint64_t ps = 0;
  N2P2Other why = N2P2Other::kFamily;
  uint32_t n = 0;  // refused reader draws of this (PS, why) in the frame
};
struct N2P2Plan {
  N2P2Why why = N2P2Why::kOff;
  size_t p2 = SIZE_MAX, last_reader = SIZE_MAX;
  uint32_t readers = 0, ps41_excluded = 0;
  uint32_t ps10 = 0;  // readers admitted by N2P2ReaderGate::admit_ps10 (0 with today's gate)
  // (G4-A) the refused readers: the first kN2P2OtherMax distinct (PS, why) with their draw counts, the refused draws
  // of further distinct ones (other_more) and all refused draws (other_draws)
  std::array<N2P2OtherPs, kN2P2OtherMax> other{};
  uint32_t other_n = 0, other_more = 0, other_draws = 0;
};
// The reader gate of the lazy P2 (G4-A): the reader's PS is a sun (ps0..ps3) or light (ps4 / 5 / 6 / 9 / 14) family
// PS, it binds 807 at exactly the family's albedo stage (NdGmAlbedoStage: ps14 stage 1, the others stage 0) and its
// sampler there is POINT / CLAMP (`point_clamp()`: asked only when the first two hold). The rename keeps 807's sampler
// and swaps only the view, so the content of I526 inside the window + ring must be today's 807: the gate keeps the
// readers to the H1 scope the plan was written for. (ps7 / ps10 of the plan text are not NdGmFamilyOf light PSs: fam.)
// P2: the reader that held every P2 census frame (rage ps10, 0x8C77233905D39099, quest/deferred/nd_d5_logic.h; no
// NdGmFamilyOf family: "fam"). admit_ps10 (the census with gta4_quest_n2_p2_track bit 2 only - never the dry / live
// plan) admits it under the light family's own terms: 807 at stage 0 alone, POINT / CLAMP there. A WHAT-IF count:
// whether ps10 may read the renamed view is not proven (no oracle of its picture; docs).
inline constexpr uint64_t kN2Ps10 = 0x8C77233905D39099ull;
struct N2P2ReaderGate {
  bool admit_ps10 = false;
  template <typename PointClamp>
  bool operator()(uint64_t ps, uint32_t mask, const PointClamp& point_clamp, N2P2Other& why) const {
    if (admit_ps10 && ps == kN2Ps10) {
#if M57_MUTANT == 20
      if (mask & 1u) return true;
#endif
      if (mask != 1u) return why = N2P2Other::kStage, false;
      if (!point_clamp(0u)) return why = N2P2Other::kSampler, false;
      return true;
    }
    const NdGmFam f = NdGmFamilyOf(ps);
    if (f != kNdGmFamSun && f != kNdGmFamLight) return why = N2P2Other::kFamily, false;
    const int st = NdGmAlbedoStage(ps);
    if (st < 0 || mask != (1u << uint32_t(st))) return why = N2P2Other::kStage, false;
    if (!point_clamp(uint32_t(st))) return why = N2P2Other::kSampler, false;
    return true;
  }
};
inline void N2P2NoteOther(N2P2Plan& p, uint64_t ps, N2P2Other why) {
  ++p.other_draws;
  for (uint32_t k = 0; k < p.other_n; ++k)
    if (p.other[k].ps == ps && p.other[k].why == why) return void(++p.other[k].n);
  if (p.other_n < kN2P2OtherMax) {
    p.other[p.other_n++] = N2P2OtherPs{ps, why, 1};
    return;
  }
  ++p.other_more;
}
// Over the frame's abstract commands (NfgCmd-like Access: size(), at(i).gm and .cw / .ch), with the NFG plan's roles.
// point_clamp(i, stage): command i's sampler at `stage` is POINT / CLAMP (NEAREST min / mag / mip, CLAMP_TO_EDGE U / V,
// no anisotropy / compare / unnormalized coordinates, only mip level 0 reachable). gate: N2P2ReaderGate (the host
// test's mutation passes another). Besides the gate's draws, every handoff sourcing 807 after P2 and every reader of
// 807 before P2 refuses the frame (handoff / pre).
// skip_touched = the plan without its `touched` scan (the census' second predicate follows the IMAGE of RT0 through the
// walk's planned swaps instead: N2P2TrackStep below); every other gate as before. Default false: the plan of today,
// unchanged.
template <typename Access, typename PointClamp, typename Gate = N2P2ReaderGate>
N2P2Plan N2P2PlanFrame(const Access& a, const NdGmRoles& r, uint32_t eye_w, uint32_t eye_h, bool r4_nops41,
                       bool win_align, const PointClamp& point_clamp, const Gate& gate = Gate{},
                       bool skip_touched = false) {
  N2P2Plan p;
  const size_t n = a.size();
  if (r.gbuf_first == kNdGmNone || !r.rt[0].Valid()) return p.why = N2P2Why::kNoP2, p;
  uint64_t g807 = 0;
  const size_t end = r.h_start != kNdGmNone ? r.h_start : n;
  for (size_t i = r.gbuf_last + 1; i < end; ++i) {
    const auto& c = a.at(i);
    if (c.gm.ColourResolve() && c.gm.source.SameHandle(r.rt[0])) {
      p.p2 = i;
      g807 = c.gm.destination;
      if (!c.gm.exp0 || c.gm.ResolveClears() || !g807 || (eye_w && (c.cw != eye_w || c.ch != eye_h)))
        return p.why = N2P2Why::kIdentity, p;
      break;
    }
  }
  if (p.p2 == SIZE_MAX) return p.why = N2P2Why::kNoP2, p;
  bool other = false;
  // a reader of this 807 before P2: it reads the previous frame's P2, which a lazy P2 leaves stale
  for (size_t i = 0; i < p.p2; ++i) {
    const auto& c = a.at(i);
    if (c.gm.SampleMask(g807) || (c.gm.kind == NdGmKind::kHandoff && c.gm.handoff_source == g807)) {
      other = true;
      N2P2NoteOther(p, c.gm.ps, N2P2Other::kPre);
    }
  }
  for (size_t i = p.p2 + 1; i < n; ++i) {
    const auto& c = a.at(i);
    if (c.gm.kind == NdGmKind::kHandoff && c.gm.handoff_source == g807) {
      // a copy of 807 into a surface reads 807's bytes, not a view: the rename cannot cover it
      ++p.readers;
      p.last_reader = i;
      other = true;
      N2P2NoteOther(p, 0, N2P2Other::kHandoff);
      continue;
    }
    const uint32_t m = c.gm.SampleMask(g807);
    if (!m) continue;
    if (c.gm.ps == kNdGmPs41) {
      ++p.ps41_excluded;
      continue;
    }
    ++p.readers;
    p.last_reader = i;
    N2P2Other why = N2P2Other::kFamily;
    if (!gate(c.gm.ps, m, [&](uint32_t stage) { return bool(point_clamp(i, stage)); }, why)) {
      other = true;
      N2P2NoteOther(p, c.gm.ps, why);
    } else if (c.gm.ps == kN2Ps10) {
      ++p.ps10;
    }
  }
  if (!p.readers) return p.why = N2P2Why::kNoReader, p;
#if M56_MUTANT == 12
  if (other && !skip_touched) return p.why = N2P2Why::kReader, p;
#else
  if (other) return p.why = N2P2Why::kReader, p;
#endif
#if M56_MUTANT == 11
  if (!r4_nops41 && !skip_touched) return p.why = N2P2Why::kR4, p;
#else
  if (!r4_nops41) return p.why = N2P2Why::kR4, p;
#endif
  for (size_t i = p.p2 + 1; i <= p.last_reader && !skip_touched; ++i) {
    const auto& c = a.at(i);
    if (c.gm.IsDraw() && c.gm.ps == kNdGmPs41) continue;  // (R4 0x20: ps41 is not recorded - it writes RT0.a)
    const bool attaches = (c.gm.IsDraw() || c.gm.kind == NdGmKind::kClear) && c.gm.AttachesColour(r.rt[0]) &&
                          [&] {
                            for (uint32_t k = 0; k < 4; ++k)
                              if ((c.gm.color_used >> k & 1u) && c.gm.color[k].SameHandle(r.rt[0])) return true;
                            return false;
                          }();
    const bool resolve_hit = c.gm.kind == NdGmKind::kResolve &&
                             ((c.gm.source.SameHandle(r.rt[0]) && c.gm.ResolveClears()) || c.gm.destination == g807);
    if (attaches || resolve_hit) return p.why = N2P2Why::kTouched, p;
  }
  if (!win_align) return p.why = N2P2Why::kAlign, p;
  p.why = N2P2Why::kWould;
  return p;
}
// ---- the P2 census by VkImage ------------------------------------------
// The image P2 copies (I526 = RT0's image at P2) followed through the walk's PLANNED resolve swaps with an own
// NdR3ImageTrack (D4's tracker, its own instance: D4's plan and debts are not touched). P2 itself is not fed (D4's
// "R itself is not tracked"). Per command, after PlanResolveSwap decided its swap: the resolve with the swap's objects
// (or none), a draw / clear by its attachments, a handoff by its destination. A touch of the CURRENT holder of I526
// before (or at) the last reader of 807 ends the frame's window (touched); after the last reader it does not matter
// (neither a touch nor a counted event). The walk keeps feeding the track past the last reader until N2P2TrackDone
// (768 / p7 after the reader are counted too).
//   768    the resolve that swaps RT0 <-> T and clears RT0's NEW image (808): I526 moves to T, not touched (counted);
//           a refused swap leaves I526 in RT0 and its clear writes it: touched (resolve);
//   p7      274's swap brings I526 into RT2 and its colour clear writes it: the PAYMENT point (NdR3ImageTrack's debt
//           (e) with e_ok) - the frame stays a candidate (step 5 would move the payment past the last reader); a
//           second clear / a read / a swap out of the holder after it ends the window (NdR3TrackResolve kinds 6-8);
//   attach  a draw / clear attaching the holder surface as a used colour (kinds 1 / 2);
//   resolve a resolve clear of the holder (3, 4), 807 resolved again (5), a resolve into the holder texture (9);
//   handoff a handoff whose destination is the holder surface (kind 11, this census only).
// Guest memory identity is NdR3PlanKey::Same (handle or EDRAM address word: conservative, as D4).
enum N2P2Touch : uint8_t { kP2T768 = 0, kP2TP7, kP2TAttach, kP2TResolve, kP2THandoff, kP2TCount };
inline constexpr const char* kP2TouchNames[kP2TCount] = {"768", "p7", "attach", "resolve", "handoff"};
struct N2P2Track {
  NdR3ImageTrack t;
  bool begun = false, reached_last = false;
  bool p7_before = false;   // the p7 payment point came before the last reader of 807
  bool touched = false;     // a touch ended the window before (or at) the last reader of 807
  uint32_t seen = 0;        // bit per N2P2Touch: 768 / p7 anywhere (not touches); a touch only before the reader
  uint8_t touch = 0xFF;     // the touch that ended the window (N2P2Touch), 0xFF none
  size_t end = SIZE_MAX;    // its command index
  size_t after = SIZE_MAX;  // the track ended AFTER the last reader here (not a touch, not counted)
};
inline void N2P2TrackBegin(N2P2Track& k, const void* rt0_surface, const NdR3PlanKey& rt0_key, uint64_t g807) {
  k = N2P2Track{};
  k.t = NdR3TrackBegin(rt0_surface, rt0_key, g807);
  k.begun = true;
}
// The class of a track end (NdR3TrackCommand / NdR3TrackResolve end kinds; 11 = this census' handoff).
inline uint8_t N2P2TouchOfEnd(uint32_t end_kind) {
#if M56_MUTANT == 17
  return end_kind == 1u ? uint8_t(kP2TAttach) : end_kind == 11u ? uint8_t(kP2THandoff) : uint8_t(kP2TResolve);
#else
  return end_kind == 1u || end_kind == 2u ? uint8_t(kP2TAttach)
                                          : end_kind == 11u ? uint8_t(kP2THandoff) : uint8_t(kP2TResolve);
#endif
}
// One walk step at command index i (after PlanResolveSwap planned its swap, if any). swap_surface / swap_texture /
// swap_gen: the planned swap of THIS resolve (nullptr / 0: none). is_last_reader: command i is the plan's last reader
// of 807 (a touch AT it still counts: conservative).
inline void N2P2TrackStep(N2P2Track& k, size_t i, const NdR3PlanCmd& c, const void* swap_surface,
                          const void* swap_texture, uint64_t swap_gen, bool is_last_reader) {
  if (!k.begun) return;
  NdR3ImageTrack& t = k.t;
  if (!t.Ended()) {
    const void* held_s = t.held_s;
    const bool had_e = t.e != SIZE_MAX;
    if (c.kind == NdR3PlanKind::kResolve) {
#if M56_MUTANT == 8
      NdR3TrackResolve(t, i, c, nullptr, c.source, nullptr, 0, true);
#else
      NdR3TrackResolve(t, i, c, swap_surface, c.source, swap_texture, swap_gen, true);
#endif
      if (!t.Ended() && swap_surface && swap_texture && swap_surface == held_s) k.seen |= 1u << kP2T768;
      if (!had_e && t.e != SIZE_MAX) {
        k.seen |= 1u << kP2TP7;
#if M57_MUTANT == 21
        k.p7_before = true;
#else
        if (!k.reached_last) k.p7_before = true;
#endif
      }
    } else if (c.kind == NdR3PlanKind::kDraw || c.kind == NdR3PlanKind::kClear) {
      NdR3TrackCommand(t, i, c);
    } else if (c.kind == NdR3PlanKind::kHandoff) {
#if M56_MUTANT != 9
      if (t.held_s && c.handoff_destination.Same(t.key_s)) {
        t.end = i;
        t.end_kind = 11;
      }
#endif
    }
    if (t.Ended()) {
      if (k.reached_last) {
        k.after = i;  // (after the last reader: neither a touch nor a counted event)
      } else {
        k.end = i;
        k.touch = N2P2TouchOfEnd(t.end_kind);
        k.seen |= 1u << k.touch;
#if M56_MUTANT != 10
        k.touched = true;
#endif
      }
    }
  }
  if (is_last_reader) k.reached_last = true;
}
// Where the walk stops feeding the track (the glue's N2P2TrackWalk and the host tests share it): a touch decided the
// frame, or the last reader was passed and the track ended (nothing later can be counted). Otherwise the walk feeds
// every command up to the frame's end hook.
inline bool N2P2TrackDone(const N2P2Track& k) { return k.touched || (k.reached_last && k.t.Ended()); }
// The census verdict of a frame: the plan without `touched` (N2P2PlanFrame skip_touched) said would, the walk reached
// the last reader and nothing touched I526's holder before it. Otherwise the plan's own reason; kTouched when the image
// track refused (checked BEFORE reached_last: the walk stops at a touch, so a touch before the reader leaves
// reached_last false); kNoP2 when the track never began or never reached the last reader (a defect of the hook:
// N2P2TrackMiss, counted in miss=).
inline N2P2Why N2P2TrackVerdict(N2P2Why plan_without_touched, const N2P2Track& k) {
  if (plan_without_touched != N2P2Why::kWould) return plan_without_touched;
  if (!k.begun) return N2P2Why::kNoP2;
#if M56_MUTANT == 13
  if (!k.reached_last) return N2P2Why::kNoP2;  // (the order of the first version)
#endif
  if (k.touched) return N2P2Why::kTouched;
  if (!k.reached_last) return N2P2Why::kNoP2;
  return N2P2Why::kWould;
}
// A frame the census plan took (would) whose track gave no verdict: never begun, or the walk ended before the last
// reader without a touch (counted in miss=, and as no_p2 in why=).
inline bool N2P2TrackMiss(N2P2Why plan_without_touched, const N2P2Track& k) {
  return plan_without_touched == N2P2Why::kWould && N2P2TrackVerdict(plan_without_touched, k) == N2P2Why::kNoP2;
}

// The record-time rule of the live P2 lazy (kept for the build after O-P2-draw): P2 is still recorded on
// whole-eye frames, before a predicted window change, when ps41 records, and on plan refusals.
inline bool N2P2Record(bool whole_eye, bool next_window_same, bool ps41_recorded, bool plan_would) {
  return whole_eye || !next_window_same || ps41_recorded || !plan_would;
}

// The n2 line's p2_other= (G4-A): per (PS, why) the planned frames it refused (and its refused draws) over the 5 s
// window; the first kMax distinct (PS, why) are kept. Text: the PS's short name (ps4 ..) or its 16 hex digits,
// ":<why>*<frames>", most frames first, at most `limit` entries, then "+<k>" = the distinct entries not printed and
// "/<u>" = the refusals no entry holds, in frames (an entry past kMax, a plan's distinct PSs past kN2P2OtherMax);
// "-" when nothing was refused.
struct N2P2OtherTally {
  static constexpr size_t kMax = 32;
  struct Entry {
    uint64_t ps = 0;
    N2P2Other why = N2P2Other::kFamily;
    uint64_t frames = 0, draws = 0;
  };
  std::vector<Entry> e;
  uint64_t dropped = 0, more_frames = 0;  // (frames: an entry past kMax / a plan with other_more)
  void Add(const N2P2Plan& p) {
    for (uint32_t k = 0; k < p.other_n; ++k) {
      const N2P2OtherPs& o = p.other[k];
      auto it = std::find_if(e.begin(), e.end(), [&](const Entry& x) { return x.ps == o.ps && x.why == o.why; });
      if (it == e.end()) {
        if (e.size() >= kMax) {
          ++dropped;
          continue;
        }
        e.push_back(Entry{o.ps, o.why, 0, 0});
        it = e.end() - 1;
      }
      ++it->frames;
      it->draws += o.n;
    }
    if (p.other_more) ++more_frames;
  }
  void Reset() {
    e.clear();
    dropped = more_frames = 0;
  }
  std::string Text(size_t limit = 8) const {
    if (e.empty() && !dropped && !more_frames) return "-";
    std::vector<Entry> s = e;
    std::stable_sort(s.begin(), s.end(), [](const Entry& x, const Entry& y) { return x.frames > y.frames; });
    std::string t;
    char buf[64];
    for (size_t k = 0; k < s.size() && k < limit; ++k) {
      const char* name = s[k].ps ? NdGmPsName(s[k].ps) : "nops";  // (nops: a handoff / a mark - no pixel shader)
      if (name)
        std::snprintf(buf, sizeof(buf), "%s%s:%s*%llu", t.empty() ? "" : ",", name, kP2OtherNames[size_t(s[k].why)],
                      (unsigned long long)s[k].frames);
      else
        std::snprintf(buf, sizeof(buf), "%s%016llX:%s*%llu", t.empty() ? "" : ",", (unsigned long long)s[k].ps,
                      kP2OtherNames[size_t(s[k].why)], (unsigned long long)s[k].frames);
      t += buf;
    }
    const size_t rest = s.size() > limit ? s.size() - limit : 0;
    if (rest || dropped || more_frames) {
      std::snprintf(buf, sizeof(buf), "%s+%llu", t.empty() ? "" : ",", (unsigned long long)rest);
      t += buf;
      if (dropped || more_frames) {
        std::snprintf(buf, sizeof(buf), "/%llu", (unsigned long long)(dropped + more_frames));
        t += buf;
      }
    }
    return t;
  }
};

// ---- N2-CLR: the cross-frame known clear (R3 C3) ----------------------------------------------
// A G-buffer colour slot that would LOAD a surface whose current colour content is a full clear V (the known-clear
// table: writer serial, VkImage, format, full rectangle) takes load-op CLEAR(V) instead. The window rule (R3 5.3 C3 row
// made strict): CLEAR and LOAD touch only the frame's eye window (the stereo layer clamps the render area); inside it
// the content is V only if the clear covered the same window - the clear was recorded in this frame or the previous
// one, both windowed with no window change between (NdEyeWindowFrame bits: 1 windows on, 2 whole eyes, 4 previous
// frame whole / unknown, 8 windows changed, 16 previous frame changed). Whole-eye frames take the old path.
enum class N2ClrWhy : uint8_t {
  kHit = 0,
  kNoRecord,   // no clear known for the surface
  kSerial,     // the surface was written after the clear
  kImage,      // its VkImage changed (resolve-swap rotation)
  kFormat,
  kRect,       // the clear was not full
  kOld,        // the clear is older than the previous frame
  kWindow,     // whole-eye frame / previous whole or unknown / a window change (old path)
  kInexact,    // V is not exactly representable as a load-op clear of the format
  kUnverified, // the surface's format has no O-CLR coverage (RGBA8 UNORM only) - stays LOAD
  kCount
};
inline constexpr const char* kClrWhyNames[size_t(N2ClrWhy::kCount)] = {
    "hit", "norec", "serial", "image", "format", "rect", "old", "window", "inexact", "unverified"};
struct N2ClrIn {
  bool record = false;
  bool serial_ok = false, image_ok = false, format_ok = false, full = false;
  uint32_t clear_frame = 0, frame = 0;
  uint32_t win_bits = 0;
  bool exact = false;
  bool verified = true;  // O-CLR can compare the surface's format (RGBA8 UNORM)
};
inline N2ClrWhy N2ClrDecide(const N2ClrIn& in) {
  if (!in.record) return N2ClrWhy::kNoRecord;
  if (!in.serial_ok) return N2ClrWhy::kSerial;
  if (!in.image_ok) return N2ClrWhy::kImage;
  if (!in.format_ok) return N2ClrWhy::kFormat;
  if (!in.full) return N2ClrWhy::kRect;
  if (in.frame - in.clear_frame > 1u) return N2ClrWhy::kOld;
  // windowed (1), not whole (2), previous frame windowed and known (4 clear), no change now / before (8, 16 clear)
  if ((in.win_bits & 0x1Fu) != 1u) return N2ClrWhy::kWindow;
  if (!in.exact) return N2ClrWhy::kInexact;
  if (!in.verified) return N2ClrWhy::kUnverified;
  return N2ClrWhy::kHit;
}

// ---- the oracle's compare rects --------------------------------------------------------------------
// CLR hit ~55k of ~71k slots but O-CLR never sampled (or_skip on every oracle frame). N2EyeRects read the eye windows
// from quest_stereo::NfgEyeWindow, which reports the LAST BEGUN scope's window state (Recorder::win, set in
// WBeginRendering per scope). O-CLR runs right before the G-buffer scope begins, after a non-eye (shadow) scope: win
// false -> skipped; O-MAT / leg run at the frame end, after whatever scope came last. The rects now come from the FRAME
// (N2FrameRects): whole eyes on a whole-eye frame (s.whole, from NdEyeWindowFrame), else the frame's window fractions
// (NdEyeClipInfo) with the stereo layer's EyeWindowRect rounding (N2WindowRect) - the rect every windowed eye scope of
// an eye-size image is clamped to.
struct N2Rect {
  int32_t x = 0, y = 0;
  uint32_t w = 0, h = 0;
};
// stereo_tape.cpp EyeWindowRect: normalized (x0, y0, x1, y1) -> outward-rounded pixels; false for small images or an
// empty window (the stereo layer then renders that scope unwindowed).
inline bool N2WindowRect(const float f[4], uint32_t width, uint32_t height, N2Rect& out) {
  if (width < 32 || height < 32) return false;
  const int32_t x0 = int32_t(std::floor(f[0] * float(width)));
  const int32_t y0 = int32_t(std::floor(f[1] * float(height)));
  const int32_t x1 = std::min(int32_t(std::ceil(f[2] * float(width))), int32_t(width));
  const int32_t y1 = std::min(int32_t(std::ceil(f[3] * float(height))), int32_t(height));
  if (x1 <= x0 || y1 <= y0) return false;
  out.x = std::max(x0, 0);
  out.y = std::max(y0, 0);
  out.w = uint32_t(x1 - out.x);
  out.h = uint32_t(y1 - out.y);
  return true;
}
enum class N2RectSource : uint8_t { kNone = 0, kWhole, kWindow };
// whole: this frame renders whole eyes (or is no windowed stereo frame); left / right: the frame's window fractions
// (null when the stereo layer gives none). kNone: a windowed frame without fractions (the caller skips the sample).
inline N2RectSource N2FrameRects(bool whole, const float* left, const float* right, uint32_t width, uint32_t height,
                                 N2Rect rect[2]) {
  rect[0] = rect[1] = N2Rect{0, 0, width, height};
  if (whole) return N2RectSource::kWhole;
  if (!left || !right) return N2RectSource::kNone;
  N2Rect l, r;
  // (the stereo layer windows a scope only when both eyes' rects exist; else it renders the scope whole)
  if (!N2WindowRect(left, width, height, l) || !N2WindowRect(right, width, height, r)) return N2RectSource::kWhole;
  rect[0] = l;
  rect[1] = r;
  return N2RectSource::kWindow;
}

// ---- oracle verdicts -----------------------------------------------------------------------------------------------
enum N2Verdict : uint8_t { kVPass = 0, kVFail, kVVacuous, kVControlOk, kVControlBlind, kVCount };
inline constexpr const char* kVerdictNames[kVCount] = {"PASS", "FAIL", "VACUOUS", "CONTROL_OK", "CONTROL_BLIND"};
// The negative control ids of gta4_quest_n2_neg (with bit 128): 1 c1 (s ^ 0x80), 2 c2 (s ^ 0x08), 3 c3 (3 -> 2),
// 4 c4 (MAT's right twin cleared: R must FAIL, L PASS), 5 c5 (P1' skipped one frame: FAIL while driving),
// 6 the O-CLR control (V + 1 code must FAIL), 99 the A/A null run of O-MAT-draw (not built: ignored).
// The shadow oracle samples only O-MAT-img's regions on control runs (the periphery / legacy compares are for
// clean oracle runs: a damaged MAT write would leave a damaged periphery behind).
inline constexpr uint32_t kN2NegC1 = 1, kN2NegC2 = 2, kN2NegC3 = 3, kN2NegC4 = 4, kN2NegC5 = 5, kN2NegClr = 6,
                          kN2NegAA = 99;
// One O-MAT-img sample of one eye: diffs / compared pixels, hist = the reference code histogram (256 bins).
// `motion` (c5 only): the shadow S806 changed across the skipped call (its code histogram before the call differs
// from the one after it - an independent signal, from S806 alone): no diff WITH motion means the compare cannot see
// a stale MAT (CONTROL_BLIND); no diff without motion is a parked scene (VACUOUS).
inline N2Verdict N2MatImgVerdict(uint32_t neg, uint32_t eye, uint64_t diffs, uint64_t compared,
                                 const uint32_t* hist, bool motion = false) {
  if (!compared) return kVVacuous;
  const bool control = neg >= kN2NegC1 && neg <= kN2NegC5;
  if (!control) return diffs ? kVFail : kVPass;
  if (neg == kN2NegC4 && eye == 0) return diffs ? kVFail : kVPass;  // c4: only the right twin is damaged
  if (neg == kN2NegC3 && hist && !hist[3]) return kVVacuous;         // no pixel with s == 3: the control cannot see
  if (neg == kN2NegC5 && !diffs && !motion) return kVVacuous;        // parked: P1' would have written the same bytes
  return diffs ? kVControlOk : kVControlBlind;
}
// c5's motion signal: two 256-bin histograms of S806 (before / after the skipped call) differ.
inline bool N2HistMoved(const uint32_t* before, const uint32_t* after) {
  if (!before || !after) return false;
  for (uint32_t k = 0; k < 256; ++k)
    if (before[k] != after[k]) return true;
  return false;
}

// ---- X6-MAT (the fragment decode probe) ----------------------------------------------------------
// n2_x6_ps.glsl samples, with the readers' sampler, Bias and RelaxedPrecision, a 256 x 4 RGBA8 image whose B holds
// s = x and an R8 image (view {R,R,R,R}) holding s (rows 0..2: Bias 0, +1, -1) or s ^ 1 (row 3: the control), and
// writes uvec4(bits(rgba.z), bits(r8.z), gates(rgba.z), gates(r8.z)) per texel. PASS: rows 0..2 bit-identical floats
// and gates on all 768 texels; the control row must differ on all 256 (CONTROL_OK), else CONTROL_BLIND.
struct N2X6Result {
  uint32_t bad = 0, control_same = 0, code_bad = 0;
  int32_t first_bad = -1, first_blind = -1;
  bool pass = false, control_ok = false;
};
// texel(x, y) -> std::array<uint32_t, 4> {bits a, bits b, gates a, gates b}; code(bits): the byte a float decodes to.
template <typename Texel, typename Code>
inline N2X6Result N2X6Judge(Texel&& texel, Code&& code) {
  N2X6Result r;
  for (uint32_t y = 0; y < 4; ++y)
    for (uint32_t x = 0; x < 256; ++x) {
      const std::array<uint32_t, 4> t = texel(x, y);
      if (y < 3) {
        if (t[0] != t[1] || t[2] != t[3]) {
          if (r.first_bad < 0) r.first_bad = int32_t(y * 256 + x);
          ++r.bad;
        }
        if (code(t[0]) != x) ++r.code_bad;  // (informative: RGBA8 .b decodes to s / 255)
      } else if (t[0] == t[1]) {
        if (r.first_blind < 0) r.first_blind = int32_t(x);
        ++r.control_same;
      }
    }
  r.pass = r.bad == 0;
  r.control_ok = r.control_same == 0;
  return r;
}
// The byte a decoded float (its bits) stands for: round(f * 255).
inline uint32_t N2X6Code(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return uint32_t(std::lround(std::min(std::max(f, 0.0f), 1.0f) * 255.0f));
}

struct N2Tally {
  std::array<uint64_t, kVCount> v{};
  uint64_t samples = 0;
  void Add(N2Verdict x) {
    ++v[x];
    ++samples;
  }
  std::string Text(const char* name) const {
    std::string s = std::string(name) + ":";
    bool first = true;
    for (uint32_t i = 0; i < kVCount; ++i) {
      if (!v[i]) continue;
      s += (first ? "" : ",") + std::string(kVerdictNames[i]) + "=" + std::to_string(v[i]);
      first = false;
    }
    if (first) s += "-";
    return s;
  }
  N2Tally Minus(const N2Tally& o) const {
    N2Tally d;
    for (uint32_t i = 0; i < kVCount; ++i) d.v[i] = v[i] - o.v[i];
    d.samples = samples - o.samples;
    return d;
  }
};

}  // namespace quest_n2
