// The night M1 gap - a light's stencil mark whose vertex shader samples textures may borrow the open scope (like
// today's marks without VS textures) when every sampled image is proven harmless. Pure logic, std only. Level A (CPU
// textures) only; level B (GPU-produced textures, after reading PlanResolveSwap / ExecuteResolveSwap) is NOT built:
// such stages refuse ("gpu").
//
// Why level A is exact. Today's gate refuses any VS texture; the comment at the gate (graphics_system.cpp, "This
// point follows the operations/probes that can end the active pass") says a setup draw reads nothing, so keeping
// the open colour bindings adds no feedback hazard. With a VS texture the only new question is the sampled image:
//   1. it must be the image the draw really samples. quest_sampled_views[stage] alone does NOT prove it:
//      PrepareFrameTextures stores image->resource.view there even when the descriptor gets another view (a planned
//      resolve swap via prepared_texture_views_, the D5 reader's stencil alias, the temporal scene binding) and the
//      reuse / memo / lean paths copy it from another draw. So the full binding path of THIS walk also marks a stage
//      "direct" (NativeCommand::quest_m58_vs_direct, stamped with the walk serial quest_m58_vs_walk) only when the
//      view written to the descriptor is the prepared image's own view with none of those substitutions; every other
//      path leaves the stage unproven. Admitted: direct && the sampled view equals the view of
//      native_texture_images_[generation] (non-null image, non-null memory); else "lookup";
//   2. a CPU generation (not gpu_produced, no packed depth source, not a reflection image) is never a resolve
//      destination nor a swap partner (those are kResolveOutput generations), so the image holds uploaded texels
//      only (else "gpu");
//   3. its layout is SHADER_READ_ONLY_OPTIMAL: its upload barrier was recorded by PrepareFrameTextures before the
//      frame's scopes, and no barrier can be recorded inside a scope, so the same barrier precedes the draw
//      whether it is drawn in the open scope or in a scope of its own (else "layout");
//   4. neither its VkImage nor its VkDeviceMemory is an attachment of the open scope (colour, depth-stencil,
//      producer depth resolve destination) - no feedback loop (else "attach"); the open scope's attachments must
//      be fully known: no N1 TAIL redirect, no temporal auxiliary attachments, no presenter / reflection target, a
//      non-null VkImage AND VkDeviceMemory for every attachment (else "scope");
//   5. frames of R2 (nd_la / nd_eo / its oracle) and N5 L refuse ("feature"): a wider reuse would change the
//      input of those mechanisms, not only the pass boundary.
// Everything else of today's gate (no PS, no depth write, stencil on, no diagnostics, placement content,
// ReuseNativeLightingAttachments: same depth view, colour write mask 0, the empty fragment shader of the
// "white coronas" fix) stays as it is: the admitted mark goes down today's reuse path.
#pragma once

#include <cstdint>

#ifndef GBAR_MUTANT  // host tests only (quest/gbar/tests/run_gbar_tests.sh); 0 in every build
#define GBAR_MUTANT 0
#endif

namespace quest_gbar {

inline constexpr uint32_t kM1VsLayoutShaderRead = 5;  // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
inline constexpr uint32_t kM1VsMaxStages = 32;
inline constexpr uint32_t kM1VsMaxScope = 12;

enum M1VsWhy : uint8_t {
  kM1Admit = 0,
  kM1Lookup,   // image / view identity not proven
  kM1Layout,   // not SHADER_READ_ONLY_OPTIMAL
  kM1Attach,   // VkImage or memory equals an attachment of the open scope
  kM1Scope,    // the open scope's attachments are not fully known
  kM1Gpu,      // GPU-produced / packed depth / reflection (level B not built)
  kM1Feature,  // R2 / N5 L / oracle frame
  kM1WhyCount
};
inline constexpr const char* kM1WhyNames[kM1WhyCount] = {"admit", "lookup", "layout", "attach",
                                                         "scope", "gpu",    "feature"};

struct M1VsStage {
  bool bound = false;        // command.textures[s] != null (else the stage reads nothing: safe)
  bool found = false;        // bindings prepared and native_texture_images_[generation] exists
  bool view_match = false;   // the draw's sampled view == that image's view (non-null)
  bool direct = false;       // this walk's full binding path wrote that very view to the descriptor (no swap)
  bool gpu = false;          // gpu_produced || packed_depth_source || is_reflection
  uint32_t layout = 0;
  uint64_t image = 0, memory = 0;
};
struct M1VsScope {
  bool known = false;
  uint32_t n = 0;
  uint64_t image[kM1VsMaxScope] = {};
  uint64_t memory[kM1VsMaxScope] = {};
  // Adds one attachment; a null image or memory (aliasing not excludable) makes the scope unknown.
  void Add(uint64_t img, uint64_t mem) {
    if (!img || (!mem && GBAR_MUTANT != 30) || n >= kM1VsMaxScope) {
      known = false;
      return;
    }
    image[n] = img;
    memory[n] = mem;
    ++n;
  }
};
// level: gta4_quest_m1_vs_hazard (1 = level A). Stages in ascending order over vs_mask; the first refusal wins
// (frame-level reasons first).
inline M1VsWhy M1VsHazard(const M1VsStage* stages, uint32_t vs_mask, const M1VsScope& scope, bool feature_live) {
  if (feature_live && GBAR_MUTANT != 14) return kM1Feature;
  if (!scope.known) return kM1Scope;
  for (uint32_t s = 0; s < kM1VsMaxStages; ++s) {
    if (!(vs_mask & (1u << s))) continue;
    const M1VsStage& t = stages[s];
    if (!t.bound) {
      if (GBAR_MUTANT == 23) break;  // (mutant: an unbound stage ends the walk)
      continue;
    }
    if (!t.found || (!t.view_match && GBAR_MUTANT != 17) || (!t.direct && GBAR_MUTANT != 31) || !t.image ||
        (!t.memory && GBAR_MUTANT != 24))
      return kM1Lookup;
    if (t.gpu && GBAR_MUTANT != 12) return kM1Gpu;
    if (t.layout != kM1VsLayoutShaderRead && GBAR_MUTANT != 13) return kM1Layout;
    for (uint32_t k = 0; k < scope.n; ++k) {
      if (scope.image[k] == t.image || (scope.memory[k] == t.memory && GBAR_MUTANT != 11)) return kM1Attach;
    }
  }
  return kM1Admit;
}

// The one decision of the gate (gbar.inc M58M1VsGate): admit only with the mode on (low byte of the bits) AND the
// rule's verdict kM1Admit; the census bit (0x100) alone never changes the gate (= today's refusal).
inline constexpr bool M1VsDecide(uint32_t bits, M1VsWhy why) {
  return ((bits & 0xFFu) != 0 || (GBAR_MUTANT == 32 && (bits & 0x100u))) && why == kM1Admit;
}

// Census counters (cumulative). All of seen / would / admit are counted at the gate, BEFORE today's
// ReuseNativeLightingAttachments (attachments, depth view, size, samples, colour write mask), which may still refuse:
//   seen    = candidates whose only refusal today is the VS texture (seen == would + sum of the refusals);
//   would   = M1VsHazard admits (any mode);
//   admit   = the gate admitted (mode on);
//   reused  = an admitted mark that ReuseNativeLightingAttachments really put into the open scope (the real
//             engagement of item C: judge C by this, not by admit);
//   noreuse = an admitted mark that ReuseNativeLightingAttachments refused (it took its own scope, as today);
//   violation = an admitted, reused mark whose target broke today's invariant (colour write mask != 0 or the
//             targets differ - the "white coronas" condition; today only an assert_true): must stay 0.
enum M1VsCount : uint32_t {
  kM1Seen = 0, kM1Would, kM1Admitted, kM1Reused, kM1NoReuse, kM1Violation, kM1WhyBase,
  kM1CountN = kM1WhyBase + uint32_t(kM1WhyCount)
};
static_assert(kM1WhyBase == 6 && kM1CountN == kM1WhyBase + uint32_t(kM1WhyCount));

}  // namespace quest_gbar
