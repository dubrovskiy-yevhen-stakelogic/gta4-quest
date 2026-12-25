// The level-0 fold of one depth image of both eyes into a host-visible buffer, as ONE function shared by
//   * HizRecord (quest/hiz/hiz_rec.inc: the census / cull and the 'occ' pass on 822, the X2 copy) - extracted from its
//     body without a change of calls, order or arguments (the command stream is the same), and
//   * HizZsrcFold (the split census' P8-source pass, gta4_quest_occ_split_zsrc: the very view the depth handoff P8
//     samples, at P8, before its draw), and
//   * the host synchronization test quest/hiz/tests/hiz_zsrc_sync_test.cpp (Vulkan loader functions + the stereo
//     layer's twin / flush model), so the barriers that test checks are the production ones.
// Header only; needs <vulkan/vulkan.h> before it. `Dfn` is any struct with the Vulkan device function members used
// below (the renderer's VulkanDevice::DeviceFunctions, the test's table).
//
// The image goes from `from` to `read` (kept when already readable; the caller's range) for the compute reads and back
// right after; the barrier pair (src: the layout's own stages | TRANSFER | COMPUTE -> COMPUTE; back: COMPUTE -> the
// layout's stages | TRANSFER | HOST, with the buffer's SHADER_WRITE -> HOST_READ) is the stereo layer's eye-image form:
// the image barrier is twinned onto the right eye's image (RightSubmit), the dispatch flushes the queued right-eye
// commands first (WDispatch), the buffer barrier makes the back barrier shared (RightFlush before it).
#pragma once

#include <array>
#include <cstdint>

namespace quest_hiz_fold {

struct FoldArgs {
  VkDevice device = VK_NULL_HANDLE;
  VkImage image = VK_NULL_HANDLE;
  VkImageSubresourceRange range{};
  VkImageLayout from = VK_IMAGE_LAYOUT_UNDEFINED, read = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags sync_stages = 0;  // ImageLayoutSynchronization(from, aspect).stages
  VkAccessFlags sync_access = 0;         // ... .access
  VkImageView views[2] = {};             // left eye, right eye (the twin)
  VkDescriptorSet sets[2] = {};          // per eye: binding 0 sampled image, 1 storage buffer
  VkBuffer buffer = VK_NULL_HANDLE;      // the planes (push[e][3] / push[e][7] float offsets)
  VkPipeline pipe = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkQueryPool qp = VK_NULL_HANDLE;  // timestamps q0 (before) / q0 + 1 (after)
  uint32_t q0 = 0;
  uint32_t eyes = 3;               // bit e: eye e is dispatched
  int32_t push[2][12] = {};        // per eye (hiz_l0x.comp / hiz_l0.comp push block)
  uint32_t groups[2][2] = {};      // per eye: dispatch x, y
  bool barriers = true;            // false ONLY in the host test's control build (the check must see the hazard)
};

template <typename Dfn>
inline void RecordFold(const Dfn& dfn, VkCommandBuffer command_buffer, const FoldArgs& a) {
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const VkDescriptorImageInfo src{VK_NULL_HANDLE, a.views[eye], a.read};
    const VkDescriptorBufferInfo dst{a.buffer, 0, VK_WHOLE_SIZE};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (uint32_t b = 0; b < 2; ++b) {
      writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[b].dstSet = a.sets[eye];
      writes[b].dstBinding = b;
      writes[b].descriptorCount = 1;
      writes[b].descriptorType = b == 0 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    writes[0].pImageInfo = &src;
    writes[1].pBufferInfo = &dst;
    dfn.vkUpdateDescriptorSets(a.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  }
  VkImageMemoryBarrier before{};
  before.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  before.srcQueueFamilyIndex = before.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  before.image = a.image;
  before.oldLayout = a.from;
  before.newLayout = a.read;
  before.srcAccessMask = a.sync_access;
  before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  before.subresourceRange = a.range;
  if (a.barriers)
    dfn.vkCmdPipelineBarrier(command_buffer,
                             a.sync_stages | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &before);
  dfn.vkCmdResetQueryPool(command_buffer, a.qp, a.q0, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, a.qp, a.q0);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, a.pipe);
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(a.eyes & (1u << eye))) continue;
    dfn.vkCmdPushConstants(command_buffer, a.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(a.push[eye]),
                           a.push[eye]);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, a.layout, 0, 1, &a.sets[eye], 0,
                                nullptr);
    dfn.vkCmdDispatch(command_buffer, a.groups[eye][0], a.groups[eye][1], 1);
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, a.qp, a.q0 + 1);
  VkImageMemoryBarrier back = before;
  back.oldLayout = a.read;
  back.newLayout = a.from;
  back.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
  back.dstAccessMask = a.sync_access;
  VkBufferMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = a.buffer;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           a.sync_stages | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                           1, &host, a.barriers ? 1u : 0u, &back);
}

}  // namespace quest_hiz_fold
