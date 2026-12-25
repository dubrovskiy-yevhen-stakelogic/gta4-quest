// R7 v2 A-full, steps S5 / S7: the pure parts, host-tested by
// quest/deferred/tests/nd_af_layout_tests.cpp (run_af_layout_tests.sh).
//
// Header-only, no namespace of its own, no includes: the includer provides <cstdint>, <cstring>
// and the Vulkan types (<vulkan/vulkan.h> or the SDK's api.h). Included at global scope by
// quest/xr/quest_xr.cpp (S5, device creation) and inside rex::graphics::gta4_native by
// quest/deferred/nd_af_window.inc (S7, graphics_system.cpp).
//
// S5. NonUniform: VkPhysicalDeviceVulkan12Features::shaderSampledImageArrayNonUniformIndexing is
// set in the struct the SDK already chains (never a new struct: VUID-VkDeviceCreateInfo-pNext-02830
// forbids VkPhysicalDeviceDescriptorIndexingFeatures next to Vulkan12Features). The bit only allows
// the capability SampledImageArrayNonUniformIndexing; modules without it are not affected.
//
// S7. The record window ring: kNdAfRingSegments-many segments (the worker constant ring's segment
// count, kWorkerRingSegments in graphics_system.cpp: a segment is rewritten six frames later, after
// the recorder waited for the GPU past it), each kNdAfRingSegmentBytes =
// 4 MiB of window starts plus a 64 KiB tail, so a window opened anywhere below 4 MiB ends inside
// its own segment. Windows start at multiples of 64. A window is the descriptor range of binding 0
// of the nd set (65536 bytes):
//   [0, 4096) the head's vertex bank, [4096, 4112) header uvec4 {nwin - 1, 0, 0, 0},
//   [4112 + q * R * 16, ...) record q (nd_spirv_member.h).
#pragma once

// The ring constants and NdAfRingWindowStart (std only; nd_af_runs_plan.h needs them without
// Vulkan): nd_af_ring.h.
#include "nd_af_ring.h"

// Device limits the nd set needs: a 64 KiB uniform range and window offsets that are multiples
// of 64 must be legal dynamic offsets. nullptr = fine, else the refusal reason.
constexpr const char* NdAfLayoutLimitsRefusal(uint64_t max_uniform_buffer_range,
                                              uint64_t min_uniform_buffer_offset_alignment,
                                              uint32_t max_descriptor_set_uniform_buffers_dynamic) {
  if (max_uniform_buffer_range < kNdAfRingWindowBytes) return "max_uniform_buffer_range";
  if (!min_uniform_buffer_offset_alignment ||
      min_uniform_buffer_offset_alignment > kNdAfRingAlign ||
      (kNdAfRingAlign % min_uniform_buffer_offset_alignment) != 0)
    return "min_uniform_buffer_offset_alignment";
  if (max_descriptor_set_uniform_buffers_dynamic < 3) return "max_uniform_buffers_dynamic";
  return nullptr;
}

// ---------------------------------------------------------------------------------- S5 --
struct NdAfNonUniform {
  bool requested = false;  // gta4_quest_nd_nonuniform / debug.gta4.nd_nonuniform
  bool supported = false;  // the physical device reports the feature
  bool enabled = false;    // set in the device create info's chain
  const char* reason = "off";
  VkBool32* bit = nullptr;     // the member written (enabled only), for NdAfUndoNonUniform
  VkBool32 previous = VK_FALSE;
};

// The chain is the SDK's own (const_cast): when the XR device creation fails, the SDK creates the
// device itself from the same chain, so the bit is put back (NonUniformSampledEnabled() is false
// then, and the device must be exactly as without the request).
inline void NdAfUndoNonUniform(NdAfNonUniform& r) {
  if (r.bit) *r.bit = r.previous;
  r.bit = nullptr;
  r.enabled = false;
  r.reason = "undone";
}

// `chain`: VkDeviceCreateInfo::pNext (the structs are the caller's; only an existing
// shaderSampledImageArrayNonUniformIndexing member is written). `supported` comes from
// vkGetPhysicalDeviceFeatures2 with VkPhysicalDeviceVulkan12Features (NdAfQueryNonUniform).
inline NdAfNonUniform NdAfEnableNonUniform(const void* chain, bool requested, bool supported) {
  NdAfNonUniform r;
  r.requested = requested;
  r.supported = supported;
  if (!requested) return r;
  if (!supported) {
    r.reason = "unsupported";
    return r;
  }
  VkBool32* vk12 = nullptr;
  VkBool32* indexing = nullptr;
  for (auto* n = static_cast<VkBaseOutStructure*>(const_cast<void*>(chain)); n; n = n->pNext) {
    if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
      vk12 = &reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(n)
                  ->shaderSampledImageArrayNonUniformIndexing;
    } else if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES) {
      indexing = &reinterpret_cast<VkPhysicalDeviceDescriptorIndexingFeatures*>(n)
                      ->shaderSampledImageArrayNonUniformIndexing;
    }
  }
  if (vk12 && indexing) {
    // Already an invalid chain (02830); not ours to fix.
    r.reason = "both_feature_structs";
    return r;
  }
  VkBool32* bit = vk12 ? vk12 : indexing;
  if (!bit) {
    r.reason = "no_vulkan12_features";
    return r;
  }
  r.bit = bit;
  r.previous = *bit;
  *bit = VK_TRUE;
  r.enabled = true;
  r.reason = vk12 ? "vulkan12" : "descriptor_indexing";
  return r;
}

// Support of shaderSampledImageArrayNonUniformIndexing (false without vkGetPhysicalDeviceFeatures2).
inline bool NdAfQueryNonUniform(PFN_vkGetPhysicalDeviceFeatures2 features2, VkPhysicalDevice physical) {
  if (!features2 || !physical) return false;
  VkPhysicalDeviceVulkan12Features vk12{};
  vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  VkPhysicalDeviceFeatures2 f2{};
  f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  f2.pNext = &vk12;
  features2(physical, &f2);
  return vk12.shaderSampledImageArrayNonUniformIndexing != VK_FALSE;
}
