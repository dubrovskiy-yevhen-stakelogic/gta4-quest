// REFL (design: the header of quest/deferred/nd_af_refl.inc): the std-only parts of the A-full live path in the
// reflection scopes (gta4_quest_nd_refl, quest/deferred/nd_af_refl.inc): the frame's admitted reflection families, the
// per-draw admission (class R), the reflection block budget, the O-RF window machine, skip reasons and verdict. Host
// test: tests/nd_af_refl_tests.cpp (bash quest/deferred/tests/run_af_refl_tests.sh).
// Included at global scope by the host test and inside rex::graphics::gta4_native by nd_af_block.inc (after
// nd_af_shadow_plan.h: the run classes, NdShPhase / NdShStep) (std only, no Vulkan, no renderer type).
//
// Scope facts (K1 device stats, k1_20261114_2124/k1_stats.txt class refl; stereo_tape.cpp EyeLocked): the water
// reflection capture (ReflectionFamily::kWater, colour RGBA16F 320x180 + D32S8, ~285 draws a frame on average,
// gta_default_vs0 / ps5 73 %) and the environment reflection (kEnvironment, 256x256, ~68 draws, gta_default_vs8 / ps4)
// are SHARED scopes: their images are not eye-size, so the tape records them once and never replays them for the right
// eye (MONO, as the sun atlas of SH3). With gta4_native_water_reflection_interval / _environment_reflection_interval 2
// (default_args) they are redrawn every other frame (~570 / ~126 draws per redraw).
#pragma once

#include <cstddef>
#include <cstdint>

// gta4_quest_nd_refl bits: 1 the water reflection scope, 2 the environment reflection scope (0 = today's
// stream). kNdAfRunRefl extends nd_af_shadow_plan.h's run classes (none 0, G-buffer 1, shadow 2).
constexpr uint32_t kNdRfBitWater = 1;
constexpr uint32_t kNdRfBitEnv = 2;
constexpr uint32_t kNdRfBitsAll = kNdRfBitWater | kNdRfBitEnv;
constexpr uint8_t kNdAfRunRefl = 3;
// The lean bits a reflection run needs (as SH3's CPU gate, nd_af_shadow_plan.h kNdAfShLeanNeeded): the head
// issue 64 (members proven at the head, never recorded) and the lite bits 128 / 256.
constexpr uint32_t kNdAfRfLeanNeeded = 64u | 128u | 256u;
// gta4_quest_refl_family default: the A-full family classes a reflection run takes (nd_af_member.inc
// NdAfFamilyOf mask bits: 2 every gta_default pair, 4 the rest; never 8, the shadow families).
constexpr uint32_t kNdRfFamilyDefault = 2u | 4u;

// ReflectionFamily (title_commands.h: kMirror 0, kWater 1, kEnvironment 2) -> its gta4_quest_nd_refl bit.
inline uint32_t NdRfFamilyBit(uint32_t family) {
  return family == 1 ? kNdRfBitWater : family == 2 ? kNdRfBitEnv : 0u;
}

// ---- frame admission ----
// A family is admitted on a frame only when the record loop draws every draw of its capture: its interval
// redraws it this frame (not skip_*), it is not off (interval 0), and (water) no small-draw culling
// (gta4_native_water_reflection_min_indices: its `continue` would drop a member the head issue already drew,
// as SH3's shadow_min_indices gate). The environment capture has no min-indices cull.
struct NdRfFrameIn {
  uint32_t bits = 0;                 // gta4_quest_nd_refl
  bool skip_water = false, water_off = false;
  uint32_t water_min_indices = 0;
  bool skip_env = false, env_off = false;
};
inline uint32_t NdRfFrameFamilies(const NdRfFrameIn& in) {
  uint32_t m = 0;
  if ((in.bits & kNdRfBitWater) && !in.skip_water && !in.water_off && in.water_min_indices == 0) m |= kNdRfBitWater;
  if ((in.bits & kNdRfBitEnv) && !in.skip_env && !in.env_off) m |= kNdRfBitEnv;
  return m;
}
// Why a frame admits no reflection scope (af-refl no_admit=), the first that holds.
enum : uint8_t {
  kNdRfFrameOff,       // gta4_quest_nd_refl & 3 == 0
  kNdRfFrameHeld,      // no admitted family is redrawn this frame (interval skip / off)
  kNdRfFrameMinIdx,    // the water family is redrawn but culls small draws (water_reflection_min_indices)
  kNdRfFrameDiag,      // a diagnostic frame
  kNdRfFrameLive,      // the live path is off this frame (nd_runs < 2, a probe / oracle frame, no blocks)
  kNdRfFrameLean,      // gta4_quest_nd_runs_lean lacks 64 | 128 | 256
  kNdRfFrameOg,        // an O-G sample frame
  kNdRfFrameIdentity,  // an O-RF identity (alt 0) sample frame: A = the old path
  // (REFL override fix) this frame's Modern-shaders setting may select the modern-only native overrides the
  // reflection PSs have (forward fog: gta4_modern_shaders on, override mode not stock): their pipelines
  // then get no member pipeline (nd_af_member.inc NdAfMemberPipelineInfo ps-module), so nothing is admitted
  // (no blocks built for runs that could not open).
  kNdRfFrameModern,
  kNdRfFrameWhyCount
};
constexpr const char* kNdRfFrameWhyNames[kNdRfFrameWhyCount] = {"off", "held", "minidx",   "diag",  "live",
                                                                "lean", "og",  "identity", "modern"};
struct NdRfFrameState {
  bool diagnostic = false, live = false, lean_ok = false, og = false, identity_sample = false;
  bool modern = false;  // (override fix) Modern shaders may select overrides this frame
};
// kNdRfFrameWhyCount = admitted (families != 0).
inline uint8_t NdRfFrameWhy(const NdRfFrameIn& in, const NdRfFrameState& st, uint32_t* families) {
  const uint32_t f = NdRfFrameFamilies(in);
  if (families) *families = 0;
  if (!(in.bits & kNdRfBitsAll)) return kNdRfFrameOff;
  if (!f) {
    const bool water_redrawn = (in.bits & kNdRfBitWater) && !in.skip_water && !in.water_off;
    return water_redrawn && in.water_min_indices ? kNdRfFrameMinIdx : kNdRfFrameHeld;
  }
  if (st.diagnostic) return kNdRfFrameDiag;
  if (!st.live) return kNdRfFrameLive;
  if (!st.lean_ok) return kNdRfFrameLean;
  if (st.og) return kNdRfFrameOg;
  if (st.identity_sample) return kNdRfFrameIdentity;
  if (st.modern) return kNdRfFrameModern;
  if (families) *families = f;
  return kNdRfFrameWhyCount;
}

// ---- class R: a draw of an admitted reflection scope ----
// The run class only says which scope a run belongs to; what may be merged is decided by the unchanged
// A-full X machinery (run key NdRunLinkFail: the same target handles / formats and core, family proxy,
// masks, V_ps, shared rest, page; the head proof NdAfHeadProve; the member pipeline of the family). Class R
// keeps out what that machinery would not see as a reason: a target that is not one single-sample colour
// attachment of an admitted family (the oracle and the run key assume RT0 only), the presenter / temporal
// targets, VS-only draws (the reflection families all have a PS), a water-surface PS (its occlusion query),
// a light role (deferred_lighting draws of the environment capture: the head proof refuses them anyway).
struct NdRfDrawIn {
  bool is_reflection = false;
  uint32_t family = 0;            // NativeReflectionTarget::family
  uint32_t color_attachment_mask = 0;
  uint32_t samples = 1;           // VkSampleCountFlagBits of the target
  bool uses_presenter = false, temporal = false;
  bool has_ps = false, water_ps = false, light_role = false;
};
enum NdRfWhy : uint8_t {
  kNdRfOk,
  kNdRfTarget,    // not a reflection target / the presenter / not exactly colour attachment 0
  kNdRfFamily,    // the target's family is not admitted this frame (mirror, or its bit / redraw missing)
  kNdRfMsaa,      // a multisampled reflection (sample_count_override)
  kNdRfTemporal,  // a temporal shader target
  kNdRfPs,        // no pixel shader
  kNdRfWater,     // a water-surface PS
  kNdRfRole,      // a light role draw
  kNdRfWhyCount
};
constexpr const char* kNdRfWhyNames[kNdRfWhyCount] = {"ok", "target", "family", "msaa", "temporal", "ps", "water", "role"};
inline uint8_t NdRfClassOf(const NdRfDrawIn& d, uint32_t admitted_families) {
  if (!d.is_reflection || d.uses_presenter || d.color_attachment_mask != 1u) return kNdRfTarget;
  const uint32_t bit = NdRfFamilyBit(d.family);
  if (!bit || !(admitted_families & bit)) return kNdRfFamily;
  if (d.samples != 1) return kNdRfMsaa;
  if (d.temporal) return kNdRfTemporal;
  if (!d.has_ps) return kNdRfPs;
  if (d.water_ps) return kNdRfWater;
  if (d.light_role) return kNdRfRole;
  return kNdRfOk;
}

// ---- reflection block budget (gta4_quest_refl_block_build_mb 0 = 1, _cache_mb 0 = 12) ----
// A reflection run builds at most min(global frame budget, reflection frame budget) and nothing new once
// the resident reflection blocks reach the cap (their blocks stay until the shared LRU evicts them). The
// G-buffer budget pays what a reflection run built (as SH3's NdShBudget).
inline uint64_t NdRfBudget(uint64_t global_left, uint64_t rf_frame_left, uint64_t rf_resident, uint64_t rf_cap) {
  if (rf_resident >= rf_cap) return 0;
  return global_left < rf_frame_left ? global_left : rf_frame_left;
}

// ---- O-RF (same-frame dual record of a reflection capture) ----
// The window machine is SH3's (nd_af_shadow_plan.h NdShStep) with "atlas draw" = a draw into a reflection
// target of an admitted family whose colour attachment 0 is single-sample, with an active depth-stencil
// (NdRfOracleTarget: a depth-less draw -- the environment capture's deferred_lighting_vs20 / ps39 background
// -- is not one: before the block it is not compared, inside it it ends the block), "same surface" = the
// same colour AND depth surface as the S draw:
//   armed    -> S at the first such draw (the caller ends the open scope: the capture's leading clear is
//               applied; real colour -> T_B colour, real depth-stencil -> T_B depth);
//   in block -> every draw into the same surfaces is an entry (admitted or not); markers pass;
//   V        -> the first other command (the resolve into the reflection texture, a draw elsewhere, a
//               clear ...): the caller ends the scope (an open merged run is issued first), the entries are
//               recorded again by the old path into T_B, the real images are copied to T_A, and colour
//               (RGBA16F as float bits), depth (32-bit) and stencil (8-bit) of every pixel are compared.
inline bool NdRfOracleTarget(bool is_reflection, uint32_t family, uint32_t admitted_families,
                             uint32_t color_attachment_mask, uint32_t samples, bool has_colour_surface,
                             bool has_depth_surface) {
  const uint32_t bit = NdRfFamilyBit(family);
  return is_reflection && bit && (admitted_families & bit) && color_attachment_mask == 1u && samples == 1 &&
         has_colour_surface && has_depth_surface;
}

// Why a sample does not count (nullptr: it is a sample): as nd_af_shadow_plan.h NdShSkipReason. alt 0 =
// identity (A and B the old path; a live reflection member in A is a harness error), 2 = live.
inline const char* NdRfSkipReason(uint32_t alt, uint32_t entries, uint32_t replay_failed,
                                  uint64_t live_members_in_block, uint64_t live_members_in_b) {
  if (!entries) return "no-draws";
  if (replay_failed) return "replay-failed";
  if (live_members_in_b) return "in-b";
  if (alt == 0 && live_members_in_block) return "live-in-identity";
  if (alt != 0 && !live_members_in_block) return "vacuous";
  return nullptr;
}

enum : uint8_t { kNdRfPass, kNdRfDiff, kNdRfInvalid };
constexpr const char* kNdRfVerdictNames[3] = {"PASS", "DIFF", "INVALID"};
// The whole capture must have been compared (a dispatch that did not run leaves zero counters).
inline uint8_t NdRfVerdictOf(uint32_t px_compared, uint32_t px_expected, uint32_t diff_colour, uint32_t diff_depth,
                             uint32_t diff_stencil) {
  if (px_compared != px_expected || !px_expected) return kNdRfInvalid;
  return diff_colour || diff_depth || diff_stencil ? kNdRfDiff : kNdRfPass;
}
// The compare mask of nd_og_compare.comp (bit 0 RT0, 3 depth, 4 stencil) for the twins' aspects.
inline uint32_t NdRfCompareMask(bool depth, bool stencil) {
  return 1u | (depth ? 8u : 0u) | (stencil ? 16u : 0u);
}
