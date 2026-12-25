#pragma once
#include <cstdint>
#include <string_view>
#include "native_performance_samples.h"

namespace rex::graphics::gta4_native::performance {
// Diagnostic fallback only. It never changes render phases, pipelines,
// culling or shader selection. The label explicitly describes shader families
// because the title may submit them outside a tagged render-phase scope.
inline GpuRange ProfileShaderCategory(std::string_view vs, std::string_view ps) {
  const auto has = [](std::string_view name, std::string_view family) {
    return name.find(family) != std::string_view::npos;
  };
  if (has(vs,"/shadowzdir/")) return GpuRange::kDirectionalShadowShaders;
  if (has(vs,"/shadowz/") || has(vs,"/shadowzspot/")) return GpuRange::kLocalShadowShaders;
  if (has(ps,"/rage_postfx") || has(ps,"/gta_postfx")) return GpuRange::kComposite;
  if (has(ps,"/sky") || has(ps,"/clouds")) return GpuRange::kSkyShaders;
  if (has(vs,"/gta_im/") || has(ps,"/gta_im/")) return GpuRange::kImmediateShaders;
  if (has(ps,"/gta_particle") || has(ps,"/particle")) return GpuRange::kParticleShaders;
  if (has(vs,"/gta_default/") || has(vs,"/gta_normal") || has(vs,"/gta_spec/") ||
      has(vs,"/gta_vehicle") || has(vs,"/gta_ped/") || has(vs,"/gta_emissive"))
    return GpuRange::kMaterialShaders;
  return GpuRange::kUnattributed;
}

// The substring tests above, done once per shader file name (at RegisterShader).
// ProfileShaderCategoryFromFeatures(features(vs), features(ps)) ==
// ProfileShaderCategory(vs, ps) for every pair: the same tests in the same
// priority order, VS bits read from the VS name, PS bits from the PS.
enum ProfileShaderFeature : uint8_t {
  kProfileShaderShadowZDir = 1u << 0,  // VS: /shadowzdir/
  kProfileShaderShadowZ = 1u << 1,     // VS: /shadowz/ or /shadowzspot/
  kProfileShaderPostFx = 1u << 2,      // PS: /rage_postfx or /gta_postfx
  kProfileShaderSky = 1u << 3,         // PS: /sky or /clouds
  kProfileShaderImmediate = 1u << 4,   // VS or PS: /gta_im/
  kProfileShaderParticle = 1u << 5,    // PS: /gta_particle or /particle
  kProfileShaderMaterial = 1u << 6,    // VS: the material families
};
inline uint8_t ProfileShaderFeatures(std::string_view name) {
  const auto has = [name](std::string_view family) {
    return name.find(family) != std::string_view::npos;
  };
  uint8_t bits = 0;
  if (has("/shadowzdir/")) bits |= kProfileShaderShadowZDir;
  if (has("/shadowz/") || has("/shadowzspot/")) bits |= kProfileShaderShadowZ;
  if (has("/rage_postfx") || has("/gta_postfx")) bits |= kProfileShaderPostFx;
  if (has("/sky") || has("/clouds")) bits |= kProfileShaderSky;
  if (has("/gta_im/")) bits |= kProfileShaderImmediate;
  if (has("/gta_particle") || has("/particle")) bits |= kProfileShaderParticle;
  if (has("/gta_default/") || has("/gta_normal") || has("/gta_spec/") || has("/gta_vehicle") ||
      has("/gta_ped/") || has("/gta_emissive"))
    bits |= kProfileShaderMaterial;
  return bits;
}
inline GpuRange ProfileShaderCategoryFromFeatures(uint8_t vs, uint8_t ps) {
  if (vs & kProfileShaderShadowZDir) return GpuRange::kDirectionalShadowShaders;
  if (vs & kProfileShaderShadowZ) return GpuRange::kLocalShadowShaders;
  if (ps & kProfileShaderPostFx) return GpuRange::kComposite;
  if (ps & kProfileShaderSky) return GpuRange::kSkyShaders;
  if ((vs | ps) & kProfileShaderImmediate) return GpuRange::kImmediateShaders;
  if (ps & kProfileShaderParticle) return GpuRange::kParticleShaders;
  if (vs & kProfileShaderMaterial) return GpuRange::kMaterialShaders;
  return GpuRange::kUnattributed;
}
}  // namespace rex::graphics::gta4_native::performance
