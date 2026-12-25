// ============================================================================
// earlier: same-frame dual recording ("record a block twice in one frame, once into the real
// images and once into scratch twins, then compare"), the pieces the O-G oracle
// (nd_og_oracle.inc) shares with the method of the R2 O0 oracle (nd_la.inc NdLaOracle*) and the
// R3 O-M1 oracle (nd_r3.inc). Included by nd_og_oracle.inc, i.e. by graphics_system.cpp after
// nd_la.inc (inside namespace rex::graphics::gta4_native): it reuses nd_la.inc's NdLaBarrier,
// kNdLaDepthStages, kNdLaDepthAccess and kNdLaColourAccess as they are. R2 and R3 keep their own
// copies of the scratch / suspend code (behaviour unchanged); new oracles use these.
//
// The method:
//   * scratch twins: eye-size images created with vkCreateImage through the stereo layer, so
//     the stereo tape gives them right-eye twins of their own (EyeLocked: 2D, eye extent, one
//     layer), and the replay scope on them is an eye scope the tape replays for the right eye
//     with the right eye's camera, window and foveation, like the real one;
//   * seed: image -> image copies of the real images' content at the block's start into the
//     twins (the tape repeats copies on eye images on their twins: the right eye is seeded
//     from the right eye's real content);
//   * replay: the block's draws recorded again through the renderer's own Record* functions
//     with the target's views swapped for the twins' views, the ND per-draw hooks suspended
//     (NdDrSuspendHooks) so no probe, census or capture sees the replay (nor the A-full live
//     path -- a replay records the old path; the O-G alt 4 live oracle's B);
//   * dead skip (stereo_tape.cpp dead:): an eye image without a consumer for 120 frames is
//     "idle" and transfers into it are skipped. A scratch twin is used only every N-th frame, so
//     the user consumes it before seeding it (ConsumeTexel: a 1-texel readback consumes the
//     image, WCopyImageToBuffer -> dead::ConsumeImage).

namespace nd_dr {

// One scratch image (eye size, device local, optimal tiling, one mip / layer).
struct Image {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;          // attachment view: every aspect of `aspect`
  VkImageView depth_view = VK_NULL_HANDLE;    // depth-stencil: depth-only (sampling)
  VkImageView stencil_view = VK_NULL_HANDLE;  // depth-stencil: stencil-only (sampling)
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspect = 0;
  uint32_t width = 0, height = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;  // tracked by the user
};

// A 2D view of `image` with `aspect` (vkCreateImageView through the stereo layer: an eye
// image's view gets a twin view on first use by the tape or quest_stereo::NdTwinView).
inline VkImageView CreateView(const ui::vulkan::VulkanDevice* device, VkImage image,
                              VkFormat format, VkImageAspectFlags aspect) {
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {aspect, 0, 1, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  if (device->functions().vkCreateImageView(device->device(), &vi, nullptr, &view) != VK_SUCCESS)
    return VK_NULL_HANDLE;
  return view;
}

inline void DestroyImage(const ui::vulkan::VulkanDevice* device, Image& image) {
  if (device) {
    const auto& dfn = device->functions();
    const VkDevice d = device->device();
    for (VkImageView view : {image.view, image.depth_view, image.stencil_view})
      if (view) dfn.vkDestroyImageView(d, view, nullptr);
    if (image.image) dfn.vkDestroyImage(d, image.image, nullptr);
    if (image.memory) dfn.vkFreeMemory(d, image.memory, nullptr);
  }
  image = Image{};
}

// Colour (aspect COLOR) or depth-stencil (DEPTH and / or STENCIL) scratch image with
// attachment, sampled and transfer usage. False: nothing is left allocated.
inline bool CreateImage(const ui::vulkan::VulkanDevice* device, VkFormat format,
                        VkImageAspectFlags aspect, uint32_t width, uint32_t height, Image& out) {
  out = Image{};
  const auto& dfn = device->functions();
  const VkDevice d = device->device();
  const bool colour = (aspect & VK_IMAGE_ASPECT_COLOR_BIT) != 0;
  VkImageCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ci.imageType = VK_IMAGE_TYPE_2D;
  ci.format = format;
  ci.extent = {width, height, 1};
  ci.mipLevels = 1;
  ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = (colour ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) |
             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
             VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  out.format = format;
  out.aspect = aspect;
  out.width = width;
  out.height = height;
  const auto fail = [&] {
    DestroyImage(device, out);
    return false;
  };
  if (dfn.vkCreateImage(d, &ci, nullptr, &out.image) != VK_SUCCESS) {
    out.image = VK_NULL_HANDLE;
    return fail();
  }
  VkMemoryRequirements requirements;
  dfn.vkGetImageMemoryRequirements(d, out.image, &requirements);
  const uint32_t types = requirements.memoryTypeBits & device->memory_types().device_local;
  if (!types) return fail();
  VkMemoryAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = uint32_t(std::countr_zero(types));
  if (dfn.vkAllocateMemory(d, &allocate, nullptr, &out.memory) != VK_SUCCESS) {
    out.memory = VK_NULL_HANDLE;
    return fail();
  }
  if (dfn.vkBindImageMemory(d, out.image, out.memory, 0) != VK_SUCCESS) return fail();
  out.view = CreateView(device, out.image, format, aspect);
  if (!out.view) return fail();
  if (!colour) {
    if (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) {
      out.depth_view = CreateView(device, out.image, format, VK_IMAGE_ASPECT_DEPTH_BIT);
      if (!out.depth_view) return fail();
    }
    if (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) {
      out.stencil_view = CreateView(device, out.image, format, VK_IMAGE_ASPECT_STENCIL_BIT);
      if (!out.stencil_view) return fail();
    }
  }
  return true;
}

// The attachment layout of a scratch image and its stages / accesses.
inline VkImageLayout AttachmentLayout(const Image& image) {
  return (image.aspect & VK_IMAGE_ASPECT_COLOR_BIT) ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                                                    : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
}
inline VkPipelineStageFlags AttachmentStages(const Image& image) {
  return (image.aspect & VK_IMAGE_ASPECT_COLOR_BIT) ? VkPipelineStageFlags(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
                                                    : kNdLaDepthStages;
}
inline VkAccessFlags AttachmentAccess(const Image& image) {
  return (image.aspect & VK_IMAGE_ASPECT_COLOR_BIT) ? kNdLaColourAccess : kNdLaDepthAccess;
}
// Read-only sampled layout (compute compare).
inline VkImageLayout SampledLayout(VkImageAspectFlags aspect) {
  return (aspect & VK_IMAGE_ASPECT_COLOR_BIT) ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                              : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
}

// Dead skip: a 1-texel readback of the scratch image into `buffer` at `offset` (16-byte
// aligned, 16 bytes free) marks it consumed this frame, so the seed copy that follows is never
// skipped as a transfer into an idle eye image. The content read is irrelevant (the image is
// re-seeded right after): the image goes UNDEFINED -> TRANSFER_SRC (after every earlier use).
template <typename Functions>
void ConsumeTexel(const Functions& dfn, VkCommandBuffer command_buffer, Image& image,
                  VkBuffer buffer, VkDeviceSize offset) {
  NdLaBarrier(dfn, command_buffer, image.image, image.aspect, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = offset;
  // One aspect per region: colour, else depth if present, else stencil.
  copy.imageSubresource = {(image.aspect & VK_IMAGE_ASPECT_COLOR_BIT)   ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                           : (image.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                                        : VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT),
                           0, 0, 1};
  copy.imageExtent = {1, 1, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             buffer, 1, &copy);
  image.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
}

// The seed: `real` (in `real_layout`, synchronised as `real_sync`, every aspect of `aspect`)
// -> `twin`, image -> image over the whole image; `real` returns to its layout, `twin` ends in
// its attachment layout. The twin's previous content is discarded (UNDEFINED, after every
// earlier use: a failed replay may have left it an attachment).
template <typename Functions>
void Seed(const Functions& dfn, VkCommandBuffer command_buffer, VkImage real,
          VkImageLayout real_layout, VkPipelineStageFlags real_stages, VkAccessFlags real_access,
          VkImageAspectFlags aspect, Image& twin) {
  NdLaBarrier(dfn, command_buffer, real, aspect, real_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              real_stages, real_access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, twin.image, aspect, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy copies[2]{};
  uint32_t count = 0;
  for (const VkImageAspectFlags a : {VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT),
                                     VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                     VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)}) {
    if (!(aspect & a) || count >= 2) continue;
    VkImageCopy& c = copies[count++];
    c.srcSubresource = {a, 0, 0, 1};
    c.dstSubresource = c.srcSubresource;
    c.extent = {twin.width, twin.height, 1};
  }
  dfn.vkCmdCopyImage(command_buffer, real, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, twin.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, copies);
  NdLaBarrier(dfn, command_buffer, real, aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, real_layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, real_stages, real_access);
  NdLaBarrier(dfn, command_buffer, twin.image, aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              AttachmentLayout(twin), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              AttachmentStages(twin), AttachmentAccess(twin));
  twin.layout = AttachmentLayout(twin);
}

}  // namespace nd_dr

// The ND per-draw hooks a replay must not trigger (a replay records the same NativeCommand
// objects a second time: a probe that chose one of them by pointer would act twice).
struct Gta4NativeGraphicsSystem::NdDrHooks {
  bool frame_active = false, light = false, census = false, stats = false;
  quest_ndp::NdpId r7 = nullptr;
  quest_ndp::NdpId e9_skip = nullptr;
  quest_ndp::NdpId e9_head = nullptr;
  quest_ndp::NdpId cull = nullptr;
  quest_ndp::NdpId census_query = nullptr;
  quest_ndp::NdpId af_member = nullptr;  // R7 v2 A-full S8 (nd_af_block.inc)
  bool af_live = false, af_live_open = false;  // R7 v2 A-full (nd_af_member.inc live path)
  quest_ndp::NdpId gc = nullptr;      // R7 v2 D3 (nd_gcull.inc): the entry to record
  quest_ndp::NdpId gc_ind = nullptr;  // The indirect draw prepared
};

// Hooks off (R0 census / stats, R1 capture, R7 probes, E9 run probe, E8 cull probe), the
// bound-state cache forgotten (the replay binds into other attachments).
void Gta4NativeGraphicsSystem::NdDrSuspendHooks(NdDrHooks& saved) {
  saved.frame_active = nd_frame_active_;
  saved.light = nd_light_frame_;
  saved.census = nd_census_frame_;
  saved.stats = nd_stats_frame_;
  saved.r7 = nd_r7_draw_;
  saved.e9_skip = nd_e9_skip_;
  saved.e9_head = nd_e9_head_;
  saved.cull = nd_cull_draw_;
  saved.census_query = nd_v2_query_;
  saved.af_member = nd_af_member_;
  nd_af_member_ = nullptr;
  saved.gc = nd_gc_draw_;
  saved.gc_ind = nd_gc_ind_;
  nd_gc_draw_ = nd_gc_ind_ = nullptr;
  // A replay records the OLD path (no live merged run: the O-G alt 4 live oracle's B, and every
  // other replay -- R3 / O-G alt 0..3 -- where the live gate refused anyway). The live path's
  // state is kept as it was (a run is never open here: the caller ended the scope).
  saved.af_live = nd_af_live_frame_;
  saved.af_live_open = nd_af_live_open_;
  nd_af_live_frame_ = nd_af_live_open_ = false;
  nd_frame_active_ = nd_light_frame_ = nd_census_frame_ = nd_stats_frame_ = false;
  nd_r7_draw_ = nd_e9_skip_ = nd_e9_head_ = nd_cull_draw_ = nd_v2_query_ = nullptr;
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  quest_stereo::NdGbSysmemHold(true);  // GB-SYSMEM: a replay (O-G B) records the stock layouts
#endif
}

void Gta4NativeGraphicsSystem::NdDrRestoreHooks(const NdDrHooks& saved) {
  nd_frame_active_ = saved.frame_active;
  nd_light_frame_ = saved.light;
  nd_census_frame_ = saved.census;
  nd_stats_frame_ = saved.stats;
  nd_r7_draw_ = saved.r7;
  nd_e9_skip_ = saved.e9_skip;
  nd_e9_head_ = saved.e9_head;
  nd_cull_draw_ = saved.cull;
  nd_v2_query_ = saved.census_query;
  nd_af_member_ = saved.af_member;
  nd_gc_draw_ = saved.gc;
  nd_gc_ind_ = saved.gc_ind;
  nd_af_live_frame_ = saved.af_live;
  nd_af_live_open_ = saved.af_live_open;
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  quest_stereo::NdGbSysmemHold(false);
#endif
}
