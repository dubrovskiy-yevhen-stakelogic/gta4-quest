#pragma once
// PVAR (gta4_quest_recipe_variants): which variant pipeline keys the persistent recipe list (<cache>.bin.recipes) may
// store, how a stored record names its key variant, and how replay rebuilds the stage modules the live path
// (GetOrCreatePipeline) chose for that key. Pure (std only): the host test (quest/pvar/tests/pvar_tests.cpp) runs this
// code, graphics_system.cpp calls it.
//
// The tag lives in Snapshot::shaders[0].variant above the module variant (native_pipeline_recipe.h kVariantTag...):
//   bits 0..7 module variant 0..11 | bit 8 tag | bit 9 temporal_shader | bits 10..15 policy version (kTagPolicy) |
//   bits 16..23 nd_light_variant | bits 24..31 nd_geom_variant.
// The policy version names the meaning of the variant numbers and of the storable sets below: a tagged record of any
// other version is refused at load (an older build wrote 0 - its tagged records drop once). Renumbering a stored
// variant or changing what its module is = bump kTagPolicy (graphics_system.cpp pins the numbers literally). The key's
// own variant bytes (nd_light / nd_geom / nfg) sit in what was the key's tail padding in older files, so the loader
// never trusts them: it zeroes them and takes the values from the tag. temporal_shader is a real key field (never
// stored before, so 0 in every older record); a record whose key says temporal but has no tag is refused.
#include <cstdint>

#include "n1/n1_f2_family_logic.h"  // quest_f2fam: the composite family decision (std only)

namespace quest_pvar {

inline constexpr uint32_t kModuleVariantMask = 0xFFu;
inline constexpr uint32_t kTag = 1u << 8;
inline constexpr uint32_t kTagTemporal = 1u << 9;
inline constexpr uint32_t kTagPolicyShift = 10;
inline constexpr uint32_t kTagPolicyMask = 0xFC00u;  // bits 10..15
inline constexpr uint32_t kTagPolicy = 1;
inline constexpr uint32_t kTagPolicyBits = kTagPolicy << kTagPolicyShift;
inline constexpr uint32_t kLightShift = 16;
inline constexpr uint32_t kGeomShift = 24;
inline constexpr uint32_t kMaxModuleVariant = 11;  // 0..3 stock / override x early / late, +4 EFT, +8 colourless

// The nd_light_variant values whose fragment module replay may rebuild: player-config paths whose module is a pure
// function of (pixel shader, variant, module index (EFT ? 4: 0) + pixel module variant, stencil writes of the key),
// created once per shader and kept (each store's tried[] / modules[]). Refused: the constant-colour measurement module
// 0x60, N5's lamp module 0x68 (its slot is swapped by D's B module while a carrier re-records), the N5 sun 0x69, O-F2's
// control 0x6B, fog's reference control 0x92, the nd-la biased O0 negative controls (bit 3), D5's negative controls
// 0xA1 / 0xA3 (0xA0 | kind << 1 | neg: neg = bit 0, gta4_quest_nd_d5_oracle_neg), anything unknown.
//   nd-la early-out 1..7 (mode = v & 3 != 0) | N1 F2 HdrTap 0x6A | R4 relocation 0x80 | fog fold 0x90 / edge 0x91 |
//   D5 stencil readers 0xA0 / 0xA2 (kind 0 / 1, neg 0)
constexpr bool StorableLightVariant(uint8_t v) {
  return (v >= 1u && v <= 7u && (v & 3u) != 0) || v == 0x6Au || v == 0x80u || v == 0x90u || v == 0x91u ||
         (v & 0xFDu) == 0xA0u;
}
// nd_geom_variant: C1a (bit 0) alone. A-full member variants (bits 1..3: their own layout / vertex input) and the
// CXVS oracle (bits 4..6) are never stored.
constexpr bool StorableGeomVariant(uint8_t g) { return g == 1u; }

// A temporal key whose pixel module family depends on the menu cvar gta4_quest_composite_filter, which is not in the
// key: GetOrCreatePipeline forces the override family on the edge-blur composites while the filter is < 2
// (quest_f2fam::ForcedPixelOverride), and GetTemporalShaderModule(overridden) follows it. The temporal F6 composite
// (kPsF6ae) is forced whatever the filter, so only 7756 / 5D2A are filter-dependent here. Never stored, refused at load.
// (A non-temporal edge-blur composite record has the same dependence; that one predates PVAR - stock recipes were
// always stored - and is a known, documented case)
constexpr bool FilterDependentTemporal(bool temporal, uint64_t ps_hash) {
  return temporal && quest_f2fam::EdgeBlurComposite(ps_hash) && ps_hash != quest_f2fam::kPsF6ae;
}

struct KeyVariant {
  bool temporal = false;
  uint8_t light = 0;  // nd_light_variant
  uint8_t geom = 0;   // nd_geom_variant
  uint8_t nfg = 0;    // nfg_variant (never a recipe: no fragment stage)
  constexpr bool operator==(const KeyVariant&) const = default;
};

constexpr bool IsVariantKey(KeyVariant k) { return k.temporal || k.light || k.geom || k.nfg; }

constexpr bool StorableKeyVariant(KeyVariant k) {
  if (!IsVariantKey(k)) return true;
  if (k.nfg) return false;
  if (k.light && !StorableLightVariant(k.light)) return false;
  if (k.geom && !StorableGeomVariant(k.geom)) return false;
  if (k.temporal && k.light) return false;  // the live path refuses this pair (no early-out module for temporal)
  return true;
}

constexpr uint32_t Tag(KeyVariant k) {
  return IsVariantKey(k) ? kTag | kTagPolicyBits | (k.temporal ? kTagTemporal : 0u) |
                               uint32_t(k.light) << kLightShift | uint32_t(k.geom) << kGeomShift
                         : 0u;
}

constexpr bool TagWellFormed(uint32_t v0) {
  if (!(v0 & ~kModuleVariantMask)) return true;  // no tag
  return (v0 & kTag) && (v0 & kTagPolicyMask) == kTagPolicyBits && (v0 & (kTagTemporal | 0xFFFF0000u));
}

constexpr KeyVariant Decode(uint32_t v0) {
  return {(v0 & kTagTemporal) != 0, uint8_t(v0 >> kLightShift), uint8_t(v0 >> kGeomShift), 0};
}

// Live capture (GetOrCreatePipeline, after the identity is filled): may this key's recipe be stored, and with which
// tag. Off = the old rule (no variant key stored). ps_present: a temporal key without a pixel shader resource has a
// fragment stage replay cannot name (title hash 0): not stored. ps_hash = key.pixel_shader_hash
// (FilterDependentTemporal: not stored).
struct CaptureVerdict {
  bool store = false;
  uint32_t tag = 0;
};
constexpr CaptureVerdict Capture(KeyVariant k, bool on, bool ps_present, uint64_t ps_hash) {
  if (!IsVariantKey(k)) return {true, 0u};
  if (!on || !StorableKeyVariant(k) || (k.temporal && !ps_present) || FilterDependentTemporal(k.temporal, ps_hash))
    return {false, 0u};
  return {true, Tag(k)};
}

// Load (LoadNativePipelineRecipes, per record, after the three key variant bytes are zeroed): keep the record, and the
// key variant to restore into the key. key_temporal = the record key's temporal_shader byte, ps_hash = the record
// key's pixel_shader_hash.
struct LoadVerdict {
  bool keep = false;
  KeyVariant key{};
};
constexpr LoadVerdict Load(uint32_t v0, bool key_temporal, bool on, uint64_t ps_hash) {
  if (!(v0 & ~kModuleVariantMask)) return {!key_temporal, {}};  // untagged: a stock record (temporal never untagged)
  if (!on || !TagWellFormed(v0)) return {false, {}};
  const KeyVariant k = Decode(v0);
  if (k.temporal != key_temporal || !IsVariantKey(k) || !StorableKeyVariant(k) ||
      FilterDependentTemporal(k.temporal, ps_hash))
    return {false, {}};
  return {true, k};
}

// Replay's module choice, the live path's order (GetOrCreatePipeline):
//   stage module = temporal ? the temporal module (override = variant bit 1, late = bit 0 on the pixel stage)
//                           : the shader's stock module of the module variant (0..11);
//   pixel stage with nd_light: the early-out family module of the pixel module variant (variant & 3; the callable
//   adds the key's EFT +4 and stencil-writes rule, the same member function the live path calls);
//   then C1a (nd_geom 1): each stage's module, when it is one of its shader's stock modules with a C1a variant at the
//   same index, becomes that variant; no stage changed = the live path makes no pipeline for this key.
// Pending: a module is not available now (shader store not ready): keep the record and retry. Drop: never exact.
enum class Resolve : uint8_t { kOk, kPending, kDrop };
template <class Module, class Stock, class Temporal, class Light, class C1aSwap>
Resolve ResolveModules(KeyVariant k, uint32_t stage_count, const uint32_t (&variants)[2], Stock&& stock,
                       Temporal&& temporal, Light&& light, C1aSwap&& c1a, Module (&out)[2]) {
  if (!StorableKeyVariant(k) || k.nfg || stage_count < 1 || stage_count > 2) return Resolve::kDrop;
  for (uint32_t stage = 0; stage < stage_count; ++stage) {
    const uint32_t mv = variants[stage] & kModuleVariantMask;
    if (mv > kMaxModuleVariant) return Resolve::kDrop;
    Module m{};
    if (k.temporal) {
      if (mv > 3u) return Resolve::kDrop;  // temporal keys have neither EFT nor colourless modules
      m = temporal(stage, (mv & 2u) != 0, stage == 1 && (mv & 1u) != 0);
    } else {
      m = stock(stage, mv);
    }
    if (stage == 1 && k.light) m = light(mv & 3u);
    if (!m) return Resolve::kPending;
    out[stage] = m;
  }
  if (k.light && stage_count != 2) return Resolve::kDrop;
  if (k.geom) {
    bool any = false;
    for (uint32_t stage = 0; stage < stage_count; ++stage) any |= c1a(stage, out[stage]);
    if (!any) return Resolve::kDrop;
  }
  return Resolve::kOk;
}

// NdGeomSelectModules' swap (shared): `stock` = early, late, -, -, EFT 0, EFT 1, -, -, colourless 0, colourless 1, -, -
// (no override modules), `c1a` = the shader's C1a modules at those indices. The first stock entry equal to `module`
// decides; returns the index taken (module replaced) or -1.
template <class Module>
int C1aSwap(const Module (&stock)[12], const Module (&c1a)[12], Module& module) {
  if (!module) return -1;
  for (int i = 0; i < 12; ++i) {
    if (stock[i] != module) continue;
    if (c1a[i]) {
      module = c1a[i];
      return i;
    }
    return -1;
  }
  return -1;
}

}  // namespace quest_pvar
