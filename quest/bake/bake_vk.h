// BAKE pilot (quest/bake/bake_draw.inc): the draw layout's sets 0..kDescriptorSetCount-1 and push range, noted where
// the nd layout is made (quest/deferred/nd_af_window.inc NdAfCreatePipelineLayout) - the field draw's own pipeline
// layout is made from the very same set layouts and push range (Vulkan pipeline-layout compatibility: binding its set
// 2 disturbs neither the carrier's sets 0..1 nor the push constants). Included after the Vulkan headers.
#pragma once
#include <cstdint>

namespace quest_bake {
struct BakeVkLayouts {
  VkDescriptorSetLayout sets[4] = {};
  uint32_t count = 0;
  VkPushConstantRange push{};
  bool ok = false;
};
inline BakeVkLayouts& DrawLayouts() {
  static BakeVkLayouts l;
  return l;
}
}  // namespace quest_bake
