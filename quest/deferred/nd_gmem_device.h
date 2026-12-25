// R9 prerequisite: the VkDevice switches of the GMEM topology behind the launch cvar
// gta4_quest_nd_gmem_flags (default 0: the device is created exactly as before). Defined in
// quest/deferred/nd_gmem_device.cpp (rexui);
// called from glue/rexglue-sdk-main/src/ui/vulkan/vulkan_device.cpp by one-line hooks, read by the
// renderer (quest/deferred/nd_gmem_probe.inc) and the stereo layer (quest/stereo/stereo_tape.cpp),
// which declare GmemDeviceFlags() themselves.
//
// gta4_quest_nd_gmem_flags (bit mask, needs a relaunch):
//   0x1  the Vulkan 1.2 feature imagelessFramebuffer (RP2 with VkRenderPassAttachmentBeginInfo);
//   0x2  the extension VK_KHR_push_descriptor (the input-attachment set of RP2);
//   0x4  the feature depthBounds (R9: the sun's EQUAL 1 as depth bounds);
//   0x8  VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT on the role images (eye-size non-reflection
//        surfaces and GPU-produced eye-size textures; their stereo twins inherit the create info);
//   0x10 U3-game pipeline variants (stereo layer: every 3 x RGBA8 + D32S8 dynamic-rendering
//        pipeline gets a twin with a fourth RGBA16F attachment, write mask 0) - needed by
//        gta4_quest_nd_gmem_probe 0x10;
//   0x20 R9 RP2 pipeline twins (stereo layer ndrp2: every 1 x RGBA16F + D32S8 dynamic-rendering pipeline
//        gets a twin for the one-subpass P-H render pass) - needed by gta4_quest_nd_gmem 0x1 and
//        gta4_quest_nd_gmem_oracle; 0x40 the same for the two-subpass pass (gta4_quest_nd_gmem 0x2);
//   0x80 the feature geometryShader (GB-SYSMEM geom trigger, gta4_quest_gb_sysmem 0x10: the stereo
//        layer's no-op GS draw in the G-buffer scope).
//   0x100 the Vulkan 1.2 feature separateDepthStencilLayouts (N0 G2 debug flag; N2 will track depth /
//        stencil layouts per aspect; nothing uses them in N0).
// The "flags only" A/B of compares 0xF against 0 (three launches each, alternating).
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include <rex/ui/vulkan/api.h>

namespace quest_nd {
// vulkan_device.cpp, with the other extension requests: VK_KHR_push_descriptor when bit 0x2.
void GmemRequestExtensions(std::unordered_map<std::string, bool*>& requested);
// vulkan_device.cpp, after the Vulkan 1.2 features: imagelessFramebuffer (0x1), depthBounds (0x4)
// and geometryShader (0x80) when the device supports them; records which switches are in force.
void GmemEnableFeatures(const VkPhysicalDeviceFeatures& supported, VkPhysicalDeviceFeatures& enabled,
                        const VkPhysicalDeviceVulkan12Features& supported_1_2,
                        VkPhysicalDeviceVulkan12Features& enabled_1_2, bool has_1_2);
// The switches in force after device creation (the bits above; 0x1 / 0x2 / 0x4 / 0x80 only when the
// device supported them). 0 before the device is created.
uint32_t GmemDeviceFlags();
}  // namespace quest_nd
