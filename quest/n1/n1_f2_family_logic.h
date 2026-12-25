// f2fix: ONE decision of which pixel-shader family (stock XenosRecomp modules or the HLSL composite override) a
// pipeline of the final composite takes - used by GetOrCreatePipeline (graphics_system.cpp, the forcing of
// shader_override_selection.pixel_override and the split-mode
// key) and by N1 F2's plan (quest/n1/n1_f2.inc N1F2WalkPlan / N1F2Patchable), so the plan can never approve a family
// the pipeline does not use (the D1 defect: the plan approved the stock family while the pipeline, forced by
// gta4_quest_composite_filter < 2, asked for the override module).
// Pure header: std only, global namespace quest_f2fam (graphics_system.cpp includes it at global scope before
// QuestEdgeBlurComposite; host test quest/n1/tests/n1_tests.cpp).
#pragma once

#include <cstdint>

namespace quest_f2fam {

inline constexpr uint64_t kPsF6ae = 0xF6AEB9A606561C54ull;  // F6 composite (no DoF); also the temporal shader's
inline constexpr uint64_t kPs7756 = 0x7756A65D296806FFull;  // the two DoF composites gameplay uses
inline constexpr uint64_t kPs5d2a = 0x5D2A71133DA823F7ull;

// Composites whose overrides understand split mode 3 (no edge blur / DoF).
constexpr bool EdgeBlurComposite(uint64_t hash) { return hash == kPsF6ae || hash == kPs7756 || hash == kPs5d2a; }

// GetOrCreatePipeline's forcing of the pixel override (on top of ResolvePipelineShaderOverrides): the temporal F6
// composite, and the edge-blur composites while gta4_quest_composite_filter < 2 (0 none, 1 stipple only = default).
constexpr bool ForcedPixelOverride(uint64_t ps_hash, bool temporal_shader, uint32_t composite_filter) {
  return (temporal_shader && ps_hash == kPsF6ae) || (EdgeBlurComposite(ps_hash) && composite_filter < 2);
}
// The family the pipeline selects: resolved = ResolvePipelineShaderOverrides(...).pixel_override.
constexpr bool PixelOverrideSelected(bool resolved, uint64_t ps_hash, bool temporal_shader, uint32_t composite_filter) {
  return resolved || ForcedPixelOverride(ps_hash, temporal_shader, composite_filter);
}
// The split-mode key of the forced composites (graphics_system.cpp shared_key.split_postfx_applied): 4 = centre pixel
// only (filter 0), 3 = no edge blur (filter 1); 0 = not forced (the command's own mode stays).
constexpr uint32_t ForcedSplitMode(uint64_t ps_hash, bool temporal_composite_mode, uint32_t composite_filter) {
  if (temporal_composite_mode || !EdgeBlurComposite(ps_hash) || composite_filter >= 2) return 0;
  return composite_filter == 0 ? 4u : 3u;
}
// GetOrCreatePipeline's module index of a pixel module: (early fragment tests ? 4 : 0) + pixel_module_variant
// (override ? 2 : 0) + (late ? 1 : 0); & 3 = the source (stock early / late, override early / late).
constexpr uint32_t PixelModuleIndex(bool override_selected, bool late, bool early_fragment_tests) {
  return (early_fragment_tests ? 4u : 0u) + (override_selected ? 2u : 0u) + (late ? 1u : 0u);
}
// F2's plan: every registered source of the family (present bit i = source i registered) is patched, and the family
// has one at least.
constexpr bool FamilyOk(uint8_t present, uint8_t patched, bool override_selected) {
  const uint32_t first = override_selected ? 2u : 0u;
  uint32_t n = 0;
  for (uint32_t i = first; i < first + 2; ++i) {
    if (!(present >> i & 1u)) continue;
    ++n;
    if (!(patched >> i & 1u)) return false;
  }
  return n != 0;
}
// The pipeline's lookup (N1F2Module): the source of the module index patched.
constexpr bool ModuleOk(uint8_t patched, uint32_t index) { return index < 8u && (patched >> (index & 3u) & 1u); }

}  // namespace quest_f2fam
