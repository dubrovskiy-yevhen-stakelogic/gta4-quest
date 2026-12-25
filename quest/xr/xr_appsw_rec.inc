// The recorder's part of P2 - the final eye depth (d810 after H3/H4) far-of-2x2 at motion-vector resolution into the
// guest output's small depth target (quest_xr owned: quest/xr/quest_appsw.h AppswRecTarget), both eyes (the right
// through the stereo twin view), with a per-frame GPU time trip. Included by graphics_system.cpp inside namespace
// rex::graphics::gta4_native (after m28_thold.inc). Off (debug.gta4.xr_appsw not 2, P2 refused / tripped):
// AppswRecLatch costs one relaxed load per frame (quest_xr::AppswRecOn), the scope / end hooks test appsw_rec_on_
// only; no Vulkan object exists.
//
// Why a compute dispatch outside every scope (and not a render scope sampling the eye image): a host scope that reads
// an eye image meets the stereo layer's M4c read taint (eye image only from the next frame on), the window clamp and
// the dead skip; a dispatch meets none of them. The left eye reads the surface's DEPTH-aspect sampled view, the right
// eye quest_stereo::NdTwinView of it (as nd_og_oracle.inc; the dispatch flushes the queued right-eye replays first,
// barriers on the eye image outside scopes are mirrored onto the twin). Every command goes through dfn (the recording
// may be deferred to the vkplay tape).
//
// Which depth: the depth attachment of the LAST scene scope of the frame with an active depth attachment, not a
// reflection / the presenter, one sample, at least half the frame's area (temporal_depth_source_ is set only while
// temporal is active, and after the ND / R11 renames the guest descriptor is not necessarily d810: by attachment).
// The census (source size / id changes) is in the XR log tail ("src WxH changes N").

// TagGuestDepth flags (quest/xr/xr_appsw_logic.h kAppswDepthLeft / Right / Mono; F2': quest_census::Depth822Pack).
constexpr uint32_t kAppswRecLeft = 1u, kAppswRecRight = 2u, kAppswRecMono = 4u;

// The layout a sampled texture is read in by the downsample (D2's 822, F2'): kept when a shader can already read it,
// else DEPTH_STENCIL_READ_ONLY (depth) / SHADER_READ_ONLY (colour); the caller restores it (the tracker is never
// touched).
inline VkImageLayout AppswRecReadLayout(VkImageLayout from, bool depth) {
  const bool keep = from == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || from == VK_IMAGE_LAYOUT_GENERAL ||
                    (depth && from == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  return keep ? from : depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

struct Gta4NativeGraphicsSystem::AppswRecState {
  bool tried = false, ok = false;
  VkShaderModule cs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2] = {};  // [frame slot][eye]: a slot is reused only after CompleteNativeFrameSlot
  VkQueryPool qp = VK_NULL_HANDLE;  // (T0, T1) x 2 frame slots
  double tick_ns = 0.0;
  uint64_t mask = ~0ull;
  uint8_t ready[2] = {};
  // this frame
  uint32_t frame_w = 0, frame_h = 0;
  NativeSurfaceImage* depth = nullptr;  // the last depth scope's surface (valid within the frame, as temporal's)
  // D2 (debug.gta4.xr_appsw_depth2 1): the frame's X2 candidates; the second descriptor pool ([slot][kind][eye]; kind 0
  // d810 -> target a, kind 1 822 -> target b), made on first use; a slot's readback waits for its fence (d2_pending).
  quest_census::Depth2Pick pick;
  bool d2_tried = false, d2_ok = false;
  VkDescriptorPool d2_pool = VK_NULL_HANDLE;
  VkDescriptorSet d2_sets[2][2][2] = {};
  uint8_t d2_pending[2] = {};
  // D2's own timestamp pair per slot (outside P2's T0..T1, so P2's rec_gpu_us / trip never see it) and its own trip
  // (one frame > 20 ms or 3 in a row > 5 ms: D2 stays off for the launch)
  VkQueryPool d2_qp = VK_NULL_HANDLE;
  uint8_t d2_ts[2] = {};
  bool d2_tripped = false;
  uint32_t d2_slow = 0;
  // this frame (AppswRecLatch): D2's diagnostics proper (debug.gta4.xr_appsw_depth2 1) and F2' (P2 reads 822,
  // debug.gta4.xr_appsw_depth822 1); either one sets appsw_d2_on_ (the frame notes its depth resolves into `pick`)
  bool d2_diag = false, on822 = false;
  // APPSW_WIN (debug.gta4.xr_appsw_win >= 1 only, else nothing of it exists): the windowed downsample's pipeline
  // (xr_appsw_depth_win.comp, same set layout, 48-byte push), made on the first frame with the mode on; this
  // frame's window (quest_xr::AppswRecWindow) for P2 and D2's verify view b.
  bool win_tried = false;
  VkShaderModule win_cs = VK_NULL_HANDLE;
  VkPipelineLayout win_layout = VK_NULL_HANDLE;
  VkPipeline win_pipe = VK_NULL_HANDLE;
  int win_mode = 0;
  bool win_frame = false;
  int32_t win_rect[8] = {};
};

// APPSW_WIN: the windowed downsample's objects (first frame with debug.gta4.xr_appsw_win >= 1). On any failure the
// recorder keeps today's whole dispatch (the records stay untagged = whole; the XR guard then sees B whole).
// (templates: AppswRecState is a private member type; deduction names no private name)
template <typename RecState>
inline void AppswRecWinInit(RecState& s, const ui::vulkan::VulkanDevice* vulkan_device, int mode) {
  s.win_tried = true;
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const char* why = nullptr;
  if (!::quest_nd::kXrAppswWinSpvValid) why = "no SPIR-V";
  if (!why) {
    s.win_cs = ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kXrAppswDepthWinCsSpv,
                                                    sizeof(::quest_nd::kXrAppswDepthWinCsSpv));
    if (!s.win_cs) why = "shader module";
  }
  if (!why) {
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &s.set_layout;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.win_layout) != VK_SUCCESS) {
      s.win_layout = VK_NULL_HANDLE;
      why = "pipeline layout";
    }
  }
  if (!why) {
    VkComputePipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info.stage.module = s.win_cs;
    pipeline_info.stage.pName = "main";
    pipeline_info.layout = s.win_layout;
    if (dfn.vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &s.win_pipe) != VK_SUCCESS) {
      s.win_pipe = VK_NULL_HANDLE;
      why = "compute pipeline";
    }
  }
  if (why) {
    NdLog(fmt::format("appsw-rec: P2 window dispatch refused: {} (mode {}; the whole downsample stays)", why, mode));
    return;
  }
  NdLog(fmt::format("appsw-rec: P2 window dispatch ready (mode {} {}; xr_appsw_depth_win.comp, push 48)", mode,
                    AppswWinName(mode)));
}

// APPSW_WIN: the windowed dispatches of the frame's target (layer = eye) through the per-eye sets `sets` (bound with
// win_layout: the same set layout). Verify / neg: the whole target is filled with the sentinel first (one fill per
// eye, then a compute -> compute barrier), so a texel the window misses reads -1.0, never stale data.
template <typename RecState>
inline void AppswRecWinDispatch(RecState& s, const ui::vulkan::VulkanDevice* vulkan_device, VkCommandBuffer command_buffer,
                                VkImage target, const VkDescriptorSet sets[2], const int32_t rect[8], uint32_t src_w,
                                uint32_t src_h, uint32_t dst_w, uint32_t dst_h) {
  const auto& dfn = vulkan_device->functions();
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.win_pipe);
  if (AppswWinSentinels(s.win_mode)) [[unlikely]] {
    for (uint32_t eye = 0; eye < 2; ++eye) {
      const AppswWinDispatch f = AppswWinPlanDispatch(XrwFull(dst_w, dst_h), src_w, src_h, dst_w, dst_h, int(eye),
                                                      kAppswWinShaderFill);
      dfn.vkCmdPushConstants(command_buffer, s.win_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(f.push), f.push);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.win_layout, 0, 1, &sets[eye], 0,
                                  nullptr);
      dfn.vkCmdDispatch(command_buffer, f.gx, f.gy, 1);
    }
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = target;
    b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    b.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2);
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &b);
  }
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const XrwRect r{rect[eye * 4 + 0], rect[eye * 4 + 1], rect[eye * 4 + 2], rect[eye * 4 + 3]};
    const AppswWinDispatch d = AppswWinPlanDispatch(r, src_w, src_h, dst_w, dst_h, int(eye), kAppswWinShaderDownsample);
    if (!d.gx || !d.gy) continue;
    dfn.vkCmdPushConstants(command_buffer, s.win_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(d.push), d.push);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.win_layout, 0, 1, &sets[eye], 0,
                                nullptr);
    dfn.vkCmdDispatch(command_buffer, d.gx, d.gy, 1);
  }
}

void Gta4NativeGraphicsSystem::AppswRecInit() {
  AppswRecState& s = *appsw_rec_;
  s.tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("appsw-rec: P2 depth downsample refused: {} (the XR side sees no depth: nodepth)", why));
  };
  {  // timestamps (GPU hang safety: no new GPU pass without its trip)
    const auto& ifn = vulkan_device->vulkan_instance()->functions();
    VkPhysicalDeviceProperties props{};
    ifn.vkGetPhysicalDeviceProperties(vulkan_device->physical_device(), &props);
    uint32_t families = 0;
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, nullptr);
    std::vector<VkQueueFamilyProperties> family(families);
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, family.data());
    const uint32_t f = vulkan_device->queue_family_native_offscreen();
    const uint32_t bits = f < families ? family[f].timestampValidBits : 0;
    if (!bits || props.limits.timestampPeriod <= 0.0f) return refuse("no timestamps on the frame's queue family");
    s.tick_ns = props.limits.timestampPeriod;
    s.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = 4;
    if (dfn.vkCreateQueryPool(device, &info, nullptr, &s.qp) != VK_SUCCESS) {
      s.qp = VK_NULL_HANDLE;
      return refuse("query pool");
    }
  }
  if (!::quest_nd::kXrAppswSpvValid) return refuse("no SPIR-V");
  s.cs = ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kXrAppswDepthCsSpv,
                                              sizeof(::quest_nd::kXrAppswDepthCsSpv));
  if (!s.cs) return refuse("shader module");
  std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
  bindings[0].binding = 0;
  bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  bindings[0].descriptorCount = 1;
  bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  bindings[1].binding = 1;
  bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  bindings[1].descriptorCount = 1;
  bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout) != VK_SUCCESS)
    return refuse("set layout");
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &s.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.layout) != VK_SUCCESS)
    return refuse("pipeline layout");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = s.cs;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = s.layout;
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.pipe) != VK_SUCCESS) {
    s.pipe = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS) return refuse("descriptor pool");
  const std::array<VkDescriptorSetLayout, 4> layouts{s.set_layout, s.set_layout, s.set_layout, s.set_layout};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = s.pool;
  allocate.descriptorSetCount = 4;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &s.sets[0][0]) != VK_SUCCESS) return refuse("descriptor sets");
  s.ok = true;
  NdLog(fmt::format("appsw-rec: P2 depth downsample ready (far-of-2x2 compute, R32F x2, timestamps {:.2f} ns, trip "
                    "> 2 ms 3 in a row or > 20 ms once)",
                    s.tick_ns));
}

// RecordNativeFrame start (one relaxed load when P2 is off).
void Gta4NativeGraphicsSystem::AppswRecLatch(uint32_t width, uint32_t height) {
  appsw_rec_on_ = quest_xr::AppswRecOn();
  appsw_d2_on_ = false;
  if (!appsw_rec_on_) [[likely]] return;
  if (!appsw_rec_) appsw_rec_ = std::make_shared<AppswRecState>();
  AppswRecState& s = *appsw_rec_;
  if (!s.tried) AppswRecInit();
  s.depth = nullptr;
  s.frame_w = width;
  s.frame_h = height;
  if (!s.ok) appsw_rec_on_ = false;
  s.d2_diag = appsw_rec_on_ && quest_xr::AppswDepth2On();  // D2 (relaxed load; debug.gta4.xr_appsw_depth2 1)
  s.on822 = appsw_rec_on_ && quest_xr::AppswDepth822On();  // F2' (relaxed load; debug.gta4.xr_appsw_depth822 1)
  appsw_d2_on_ = s.d2_diag || s.on822;  // (graphics_system.h: the frame notes its depth resolves - the X2 pick)
  if (appsw_d2_on_) [[unlikely]] s.pick.Reset();
}

// D2: RecordResolve's every outcome (log_result) while appsw_d2_on_: the successful depth resolves of eye size are
// the X2 candidates (quest_census::Depth2Pick). X2 is identified at Present by its SOURCE being the surface P2 reads
// (the last eye-size depth scope = d810), not by a guest handle (ND / R11 renames): source or its placement owner.
void Gta4NativeGraphicsSystem::AppswRecNoteResolve(bool depth, bool ok, const void* source, const void* content_source,
                                                   const NativeTextureImage* destination, uint64_t generation) {
  if (!appsw_rec_ || !destination) return;
  AppswRecState& s = *appsw_rec_;
  s.pick.Note(depth, ok, source, content_source, generation, destination->width, destination->height, s.frame_w,
              s.frame_h);
}

// Scope begin (the final target of every scope, both branches): the last eye-size depth attachment of the frame.
void Gta4NativeGraphicsSystem::AppswRecNoteScope(const NativeRenderingTarget& target) {
  NativeSurfaceImage* d = target.depth_surface;
  if (!d || !target.depth_stencil_attachment_active || target.is_reflection || target.uses_presenter ||
      d->is_reflection || d->samples != VK_SAMPLE_COUNT_1_BIT || !(d->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
      !d->sampled_view || !d->resource.image)
    return;
  AppswRecState& s = *appsw_rec_;
  if (uint64_t(d->width) * d->height * 2 < uint64_t(s.frame_w) * s.frame_h) return;  // shadow maps, mirrors, phone
  s.depth = d;
  if (appsw_d2_on_) [[unlikely]] s.pick.ScopeMark();  // D2: X2 is a resolve before the last scope
}

// Before T7 RecordPresent, outside every scope (after M28GpuArmRecord): the downsample of both eyes, then
// TagGuestDepth (also with flags 0 when there was nothing to read: the XR side then knows the slot has no depth).
void Gta4NativeGraphicsSystem::AppswRecRecord(VkCommandBuffer command_buffer, VkImage presenter_image) {
  AppswRecState& s = *appsw_rec_;
  NativeSurfaceImage* d = s.depth;
  s.depth = nullptr;
  const uint64_t guest = uint64_t(presenter_image);
  quest_xr::AppswRecTargetInfo t;
  if (!d || d->layout == VK_IMAGE_LAYOUT_UNDEFINED || !quest_xr::AppswRecTarget(guest, &t) || !t.width ||
      !t.height) {
    if (s.d2_diag) [[unlikely]]  // D2 census: a frame without P2 depth has no X2 to pick
      quest_xr::AppswDepth2Census(s.pick.depth_resolves, s.pick.eye_size, 0, 0);
    quest_xr::TagGuestDepth(guest, 0, d ? d->width : 0, d ? d->height : 0, d ? d->lifetime_id : 0);
    return;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const VkImage target = reinterpret_cast<VkImage>(uintptr_t(t.image));
  const VkImageView target_view = reinterpret_cast<VkImageView>(uintptr_t(t.view));
  const uint32_t src_w = d->logical_width && d->logical_width <= d->width ? d->logical_width : d->width;
  const uint32_t src_h = d->logical_height && d->logical_height <= d->height ? d->logical_height : d->height;
  VkImageView views[2] = {d->sampled_view, VK_NULL_HANDLE};
#if REX_PLATFORM_ANDROID
  views[1] = quest_stereo::NdTwinView(d->sampled_view);
#endif
  uint32_t flags = kAppswRecLeft | (views[1] ? kAppswRecRight : kAppswRecMono);
  if (!views[1]) views[1] = views[0];  // no twin (stereo off / first frames): the right layer = the left eye
  // F2' (debug.gta4.xr_appsw_depth822 1): d810 at Present holds H3's glass / particles; the game's X2 copy 822 (d810
  // blitted before H3, read by the composite until the end of the frame) holds the world behind it. The same
  // downsample reads 822 (DEPTH view - a COLOR resolve of unknown encoding is refused -, d810's logical size, a twin
  // exactly when d810 has one) or, on any failed check, d810 for BOTH eyes; the why code rides in the flags. d810's
  // own barriers stay as they are (D2 below still reads d810 through `views`).
  VkImageView src_views[2] = {views[0], views[1]};
  NativeTextureImage* b822 = nullptr;
  VkImageLayout b822_from = VK_IMAGE_LAYOUT_UNDEFINED, b822_read = VK_IMAGE_LAYOUT_UNDEFINED;
  if (s.on822) [[unlikely]] {
    quest_census::Depth822Check c;
    c.gen = s.pick.Pick(d);
    c.after_match = s.pick.after_match;
    c.src_w = src_w;
    c.src_h = src_h;
    c.d_twin = (flags & kAppswRecRight) != 0;
    NativeTextureImage* tex = nullptr;
    VkImageView twin = VK_NULL_HANDLE;
    if (c.gen) {
      auto it = native_texture_images_.find(c.gen);
      // (never d810's own image: the barriers below would name one image in two layouts - reads as "gone")
      if (it != native_texture_images_.end() && it->second && it->second->resource.image && it->second->resource.view &&
          it->second->resource.image != d->resource.image)
        tex = it->second.get();
    }
    if (tex) {
      c.found = true;
      c.view_depth = tex->view_range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT;
      c.view_2d = tex->view_type == VK_IMAGE_VIEW_TYPE_2D;
      c.single_sample = tex->samples == VK_SAMPLE_COUNT_1_BIT;
      c.layout_defined = tex->layout != VK_IMAGE_LAYOUT_UNDEFINED;
      c.b_w = tex->logical_width && tex->logical_width <= tex->width ? tex->logical_width : tex->width;
      c.b_h = tex->logical_height && tex->logical_height <= tex->height ? tex->logical_height : tex->height;
#if REX_PLATFORM_ANDROID
      twin = quest_stereo::NdTwinView(tex->resource.view);
#endif
      c.b_twin = twin != VK_NULL_HANDLE;
    }
    const uint32_t why = quest_census::Depth822Decide(c);
    if (why == quest_census::k822Ok) {
      b822 = tex;
      src_views[0] = tex->resource.view;
      src_views[1] = twin ? twin : tex->resource.view;
      b822_from = tex->layout;
      b822_read = AppswRecReadLayout(b822_from, (tex->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0);
    }
    flags = quest_census::Depth822Pack(flags, why);
  }
  const uint32_t slot = active_frame_slot_ & 1u;
  // APPSW_WIN (debug.gta4.xr_appsw_win >= 1; off: one relaxed load per frame, today's dispatch): the window the
  // runtime will read for this frame's eye windows (+ guard), stored on the frame's record by quest_xr
  s.win_frame = false;
  s.win_mode = quest_xr::AppswWinMode();
  if (s.win_mode != 0) [[unlikely]] {
    if (!s.win_tried) AppswRecWinInit(s, vulkan_device, s.win_mode);
    if (s.win_pipe) s.win_frame = quest_xr::AppswRecWindow(guest, s.win_rect);
  }
  for (uint32_t eye = 0; eye < 2; ++eye) {
    VkDescriptorImageInfo src{VK_NULL_HANDLE, src_views[eye],
                              b822 ? b822_read : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo dst{VK_NULL_HANDLE, target_view, VK_IMAGE_LAYOUT_GENERAL};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (uint32_t b = 0; b < 2; ++b) {
      writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[b].dstSet = s.sets[slot][eye];
      writes[b].dstBinding = b;
      writes[b].descriptorCount = 1;
      writes[b].descriptorType = b == 0 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[b].pImageInfo = b == 0 ? &src : &dst;
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  }
  // The eye depth (and, mirrored, its twin) from its tracked layout to sampled; the small target to GENERAL (its old
  // content is discarded: both layers are rewritten; the previous XR-1 copy's read ordered by TRANSFER in src).
  const NativeImageLayoutSynchronization from = ImageLayoutSynchronization(d->layout, d->aspect);
  std::array<VkImageMemoryBarrier, 3> before{};  // [2]: F2' 822 (only with b822)
  for (auto& b : before) {
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  }
  before[0].image = d->resource.image;
  before[0].oldLayout = d->layout;
  before[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
  before[0].srcAccessMask = from.access;
  before[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  before[0].subresourceRange = ui::vulkan::util::InitializeSubresourceRange(d->aspect, 0, 1, 0, 1);
  before[1].image = target;
  before[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  before[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
  before[1].srcAccessMask = 0;
  before[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  before[1].subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2);
  // 822 from its tracked layout to the read layout (kept when already readable; all mips / layers, as D2)
  const NativeImageLayoutSynchronization b822_sync =
      b822 ? ImageLayoutSynchronization(b822_from, b822->aspect) : NativeImageLayoutSynchronization{};
  if (b822) [[unlikely]] {
    before[2].image = b822->resource.image;
    before[2].oldLayout = b822_from;
    before[2].newLayout = b822_read;
    before[2].srcAccessMask = b822_sync.access;
    before[2].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    before[2].subresourceRange = ui::vulkan::util::InitializeSubresourceRange(b822->aspect);
  }
  // (without 822 the source stages are HEAD's bit for bit - a default NativeImageLayoutSynchronization carries
  // TOP_OF_PIPE, so its stages are taken only with b822)
  dfn.vkCmdPipelineBarrier(command_buffer,
                           from.stages | (b822 ? b822_sync.stages : VkPipelineStageFlags(0)) |
                               VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, b822 ? 3u : 2u,
                           before.data());
  dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2);
  if (s.win_frame) [[unlikely]] {  // APPSW_WIN: only the window (inside it bit for bit today's values)
    AppswRecWinDispatch(s, vulkan_device, command_buffer, target, s.sets[slot], s.win_rect, src_w, src_h, t.width,
                        t.height);
  } else {
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe);
    for (uint32_t eye = 0; eye < 2; ++eye) {
      const int32_t push[8] = {int32_t(src_w), int32_t(src_h), 0, 0, int32_t(t.width), int32_t(t.height), int32_t(eye),
                               0};
      dfn.vkCmdPushConstants(command_buffer, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1, &s.sets[slot][eye], 0,
                                  nullptr);
      dfn.vkCmdDispatch(command_buffer, (t.width + 7) / 8, (t.height + 7) / 8, 1);
    }
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
  // 822 back to its tracked layout right away (D2 below transitions 822 from the tracked layout itself)
  if (b822) [[unlikely]] {
    VkImageMemoryBarrier back = before[2];
    back.oldLayout = b822_read;
    back.newLayout = b822_from;
    back.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    back.dstAccessMask = b822_sync.access;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             b822_sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &back);
  }
  // OCCL 1224 (quest/occl/occl_rec.inc; gta4_quest_occl): occluder tiles from the small target, still in GENERAL,
  // after P2's T1 (own timestamps and trip)
  if (occl_on_) [[unlikely]]
    OcclRecord(command_buffer, target, target_view, t.width, t.height, flags, s.win_frame ? s.win_rect : nullptr);
  // D2 (debug.gta4.xr_appsw_depth2 1, a capture requested): d810 again and the X2 copy 822 into quest_xr's own targets
  // + readback, while d810 is still sampled - AFTER P2's T1 (P2's rec_gpu_us and trip stay P2's), under D2's own
  // timestamps and trip. (`views` = d810's: D2's depth1 stays d810 with F2' on; flags_a the d810 bits.)
  if (s.d2_diag) [[unlikely]]
    AppswRecDepth2(command_buffer, guest, d, views, flags & (kAppswRecLeft | kAppswRecRight | kAppswRecMono), src_w,
                   src_h, slot);
  // Back: the eye depth to its tracked layout (the tracker is not touched: ND / R3 bookkeeping stays exact); the small
  // target to TRANSFER_SRC for the XR-1 copy (presenter thread, the SDK graphics queue, after this frame's submit).
  std::array<VkImageMemoryBarrier, 2> after = {before[0], before[1]};
  after[0].oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
  after[0].newLayout = d->layout;
  after[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
  after[0].dstAccessMask = from.access;
  after[1].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
  after[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  after[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  after[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           from.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                           uint32_t(after.size()), after.data());
  s.ready[slot] = 1;
  quest_xr::TagGuestDepth(guest, flags, src_w, src_h, d->lifetime_id);
}

// Device teardown (next to M28Release): every object of AppswRecInit, then the state goes (a re-initialised renderer
// starts with tried = false on its new device). The small targets are quest_xr's (AppswShutdown at
// BeforeDestroyDevice).
void Gta4NativeGraphicsSystem::AppswRecRelease() {
  appsw_rec_on_ = false;
  if (!appsw_rec_) return;
  AppswRecState& s = *appsw_rec_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);  // (frees the sets)
    if (s.pipe) dfn.vkDestroyPipeline(device, s.pipe, nullptr);
    if (s.layout) dfn.vkDestroyPipelineLayout(device, s.layout, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout, nullptr);
    if (s.cs) dfn.vkDestroyShaderModule(device, s.cs, nullptr);
    if (s.qp) dfn.vkDestroyQueryPool(device, s.qp, nullptr);
    if (s.d2_pool) dfn.vkDestroyDescriptorPool(device, s.d2_pool, nullptr);  // D2 (frees its sets)
    if (s.d2_qp) dfn.vkDestroyQueryPool(device, s.d2_qp, nullptr);
    if (s.win_pipe) dfn.vkDestroyPipeline(device, s.win_pipe, nullptr);  // APPSW_WIN
    if (s.win_layout) dfn.vkDestroyPipelineLayout(device, s.win_layout, nullptr);
    if (s.win_cs) dfn.vkDestroyShaderModule(device, s.win_cs, nullptr);
  }
  appsw_d2_on_ = false;
  appsw_rec_.reset();
}

// CompleteNativeFrameSlot (the slot's fence signalled): the downsample's GPU time -> quest_xr (log, trip: 3 samples in
// a row > 2 ms or one > 20 ms, quest_xr AppswRecGpu).
void Gta4NativeGraphicsSystem::AppswRecOnSlotCompleted(uint32_t slot) {
  if (!appsw_rec_ || slot >= 2) [[likely]] return;
  AppswRecState& s = *appsw_rec_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (s.d2_pending[slot]) [[unlikely]] {  // D2: the slot's readback is complete (quest_xr copies it by present id)
    s.d2_pending[slot] = 0;
    uint64_t d2_ns = 0;
    if (s.d2_ts[slot] && s.d2_qp && vulkan_device) {
      uint64_t ts[2] = {};
      if (vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), s.d2_qp, slot * 2, 2, sizeof(ts),
                                                           ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
        d2_ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
    }
    s.d2_ts[slot] = 0;
    // D2's trip (GPU hang safety): one frame > 20 ms or 3 in a row > 5 ms -> off for this launch
    s.d2_slow = d2_ns > 5000000ull ? s.d2_slow + 1 : 0;
    if (!s.d2_tripped && (d2_ns > 20000000ull || s.d2_slow >= 3)) {
      s.d2_tripped = true;
      NdLog(fmt::format("appsw-rec: D2 (debug.gta4.xr_appsw_depth2 1) TRIPPED: {:.2f} ms ({} slow in a row); off",
                        double(d2_ns) * 1e-6, s.d2_slow));
    }
    quest_xr::AppswDepth2Done(slot, d2_ns);
  }
  if (!s.ready[slot] || !s.qp) return;
  s.ready[slot] = 0;
  if (!vulkan_device) return;
  uint64_t ts[2] = {};
  if (vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), s.qp, slot * 2, 2, sizeof(ts), ts,
                                                       sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
    return;
  quest_xr::AppswRecGpu(uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns));
}

// D2 (debug.gta4.xr_appsw_depth2 1): with a capture requested, at Present, after P2's T1 (its own timestamp pair and
// trip) while d810 is in DEPTH_STENCIL_READ_ONLY: the same far-of-2x2 downsample of (a) d810 (the surface P2
// reads: after H3 forward-2, glass depth) and (b) the X2 copy "822" (the game's depth resolve of d810 before the fog and
// H3: the depth without glass; H4 / the composite read it until the end of the frame, so at Present it still holds
// it) into quest_xr's two R32F 2-layer targets, both read back for the slot (quest_xr writes xr_capture_<N>_depth1 /
// _depth2[_right].pfm + xr_capture_<N>_depth2.json for the capture of that present id). 822 is identified by the frame's
// depth resolves (RecordResolve -> AppswRecNoteResolve): the LAST successful eye-size depth resolve whose source (or
// placement owner) is d810's NativeSurfaceImage noted BEFORE the frame's last depth scope began (H3; a d810 resolve
// after it holds the glass - why_not_b 5 when only such a one exists); its destination is looked up by generation at
// Present. Its sampled view must have one aspect (DEPTH of a D32S8 / D24S8 texture, or a COLOR resolve: then .r of that
// colour format is what is written, the json names the format; no decode is applied). The right eye: the stereo twin of
// that view (quest_stereo::NdTwinView), else the left again (flags mono).
void Gta4NativeGraphicsSystem::AppswRecDepth2(VkCommandBuffer command_buffer, uint64_t guest, NativeSurfaceImage* d,
                                              const VkImageView d_views[2], uint32_t d_flags, uint32_t src_w,
                                              uint32_t src_h, uint32_t slot) {
  AppswRecState& s = *appsw_rec_;
  if (s.d2_tripped) return;  // (D2's own trip: off for this launch, the json says "no readback")
  const uint64_t gen = s.pick.Pick(d);
  quest_xr::AppswDepth2Meta meta;
  meta.flags_a = d_flags;
  meta.src_w = src_w;
  meta.src_h = src_h;
  meta.candidates = s.pick.candidates;
  meta.depth_resolves = s.pick.depth_resolves;
  meta.at_scope = s.pick.at_scope;
  meta.pick_index = s.pick.pick_index;
  meta.after_match = s.pick.after_match;
  meta.b_gen = gen;
  NativeTextureImage* tex = nullptr;
  if (!gen) {
    meta.why_not_b = s.pick.after_match ? 5u : 1u;  // 5: a d810 resolve only after the last depth scope (post-H3)
  } else if (auto it = native_texture_images_.find(gen); it == native_texture_images_.end() || !it->second ||
                                                         !it->second->resource.image || !it->second->resource.view) {
    meta.why_not_b = 2;
  } else {
    tex = it->second.get();
    const VkImageAspectFlags va = tex->view_range.aspectMask;
    meta.b_format = uint32_t(tex->format);
    meta.b_aspect = uint32_t(tex->aspect);
    meta.b_view_aspect = uint32_t(va);
    meta.b_layout = uint32_t(tex->layout);
    meta.b_w = tex->logical_width && tex->logical_width <= tex->width ? tex->logical_width : tex->width;
    meta.b_h = tex->logical_height && tex->logical_height <= tex->height ? tex->logical_height : tex->height;
    if ((va != VK_IMAGE_ASPECT_DEPTH_BIT && va != VK_IMAGE_ASPECT_COLOR_BIT) ||
        tex->view_type != VK_IMAGE_VIEW_TYPE_2D || tex->samples != VK_SAMPLE_COUNT_1_BIT) {
      meta.why_not_b = 3;
      tex = nullptr;
    } else if (tex->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
      meta.why_not_b = 4;
      tex = nullptr;
    }
  }
  // APPSW_WIN (debug.gta4.xr_appsw_win 1..4, a windowed frame; the lever mode 1 too): view b = the WINDOWED shader
  // with this frame's recorder window over the same d810 (verify / neg / negrec: sentinel -1 outside the window;
  // lever: no fill, outside = stale) instead of 822; view a stays the whole xr_appsw_depth.comp dispatch - the device
  // oracle compares them inside the runtime rect.
  const bool win_verify = s.win_mode != 0 && s.win_frame && s.win_pipe;
  if (win_verify) [[unlikely]] {
    tex = nullptr;
    meta.win_verify = uint32_t(s.win_mode);
    for (int k = 0; k < 8; ++k) meta.win_rect[k] = s.win_rect[k];
  }
  VkImageView b_views[2] = {tex ? tex->resource.view : VK_NULL_HANDLE, VK_NULL_HANDLE};
#if REX_PLATFORM_ANDROID
  if (tex) b_views[1] = quest_stereo::NdTwinView(b_views[0]);
#endif
  if (tex) meta.flags_b = kAppswRecLeft | (b_views[1] ? kAppswRecRight : kAppswRecMono);
  if (tex && !b_views[1]) b_views[1] = b_views[0];
  if (win_verify) [[unlikely]] {  // APPSW_WIN: view b reads d810 like view a (its flags)
    b_views[0] = d_views[0];
    b_views[1] = d_views[1];
    meta.flags_b = d_flags;
    meta.b_w = src_w;
    meta.b_h = src_h;
  }
  quest_xr::AppswDepth2Census(s.pick.depth_resolves, s.pick.eye_size, gen ? 1u : 0u,
                              (meta.flags_b & kAppswRecRight) ? 1u : 0u);
  quest_xr::AppswDepth2Targets t2;
  if (s.d2_pending[slot] || !quest_xr::AppswDepth2Begin(guest, slot, &t2) || !t2.width || !t2.height) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  if (!s.d2_tried) {  // the second pool: 8 sets ([slot][kind][eye]) of the same layout
    s.d2_tried = true;
    const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8},
                                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8}}};
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = 8;
    pool_info.poolSizeCount = uint32_t(sizes.size());
    pool_info.pPoolSizes = sizes.data();
    std::array<VkDescriptorSetLayout, 8> layouts;
    layouts.fill(s.set_layout);
    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorSetCount = 8;
    allocate.pSetLayouts = layouts.data();
    if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.d2_pool) == VK_SUCCESS) {
      allocate.descriptorPool = s.d2_pool;
      s.d2_ok = dfn.vkAllocateDescriptorSets(device, &allocate, &s.d2_sets[0][0][0]) == VK_SUCCESS;
    } else {
      s.d2_pool = VK_NULL_HANDLE;
    }
    VkQueryPoolCreateInfo qp_info{};  // D2's own (T0, T1) x 2 slots (P2's qp exists: s.ok)
    qp_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    qp_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qp_info.queryCount = 4;
    if (dfn.vkCreateQueryPool(device, &qp_info, nullptr, &s.d2_qp) != VK_SUCCESS) {
      s.d2_qp = VK_NULL_HANDLE;
      s.d2_ok = false;  // (no new GPU pass without its trip)
    }
    NdLog(fmt::format("appsw-rec: D2 (debug.gta4.xr_appsw_depth2 1) descriptor sets {}", s.d2_ok ? "ready" : "FAILED"));
  }
  if (!s.d2_ok) return;
  const VkImage targets[2] = {reinterpret_cast<VkImage>(uintptr_t(t2.image[0])),
                              reinterpret_cast<VkImage>(uintptr_t(t2.image[1]))};
  const VkImageView target_views[2] = {reinterpret_cast<VkImageView>(uintptr_t(t2.view[0])),
                                       reinterpret_cast<VkImageView>(uintptr_t(t2.view[1]))};
  const uint32_t kinds = (tex || win_verify) ? 2u : 1u;
  // 822's read layout: kept when already readable by a shader, else DEPTH_STENCIL_READ_ONLY (depth) /
  // SHADER_READ_ONLY (colour) and back (the tracker is not touched).
  const VkImageLayout tex_from = tex ? tex->layout : VK_IMAGE_LAYOUT_UNDEFINED;
  const bool tex_depth = tex && (tex->aspect & VK_IMAGE_ASPECT_DEPTH_BIT);
  const VkImageLayout tex_read = tex ? AppswRecReadLayout(tex_from, tex_depth) : VK_IMAGE_LAYOUT_UNDEFINED;
  for (uint32_t kind = 0; kind < kinds; ++kind)
    for (uint32_t eye = 0; eye < 2; ++eye) {
      VkDescriptorImageInfo src{VK_NULL_HANDLE, kind ? b_views[eye] : d_views[eye],
                                (kind && !win_verify) ? tex_read : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
      VkDescriptorImageInfo dst{VK_NULL_HANDLE, target_views[kind], VK_IMAGE_LAYOUT_GENERAL};
      std::array<VkWriteDescriptorSet, 2> writes{};
      for (uint32_t b = 0; b < 2; ++b) {
        writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[b].dstSet = s.d2_sets[slot][kind][eye];
        writes[b].dstBinding = b;
        writes[b].descriptorCount = 1;
        writes[b].descriptorType = b == 0 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[b].pImageInfo = b == 0 ? &src : &dst;
      }
      dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }
  const NativeImageLayoutSynchronization tex_sync =
      tex ? ImageLayoutSynchronization(tex_from, tex->aspect) : NativeImageLayoutSynchronization{};
  std::array<VkImageMemoryBarrier, 3> before{};
  for (auto& b : before) {
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  }
  for (uint32_t k = 0; k < 2; ++k) {
    before[k].image = targets[k];
    before[k].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    before[k].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    before[k].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    before[k].subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2);
  }
  uint32_t nbefore = 2;
  if (tex) {
    before[2].image = tex->resource.image;
    before[2].oldLayout = tex_from;
    before[2].newLayout = tex_read;
    before[2].srcAccessMask = tex_sync.access;
    before[2].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    before[2].subresourceRange = ui::vulkan::util::InitializeSubresourceRange(tex->aspect);  // all mips / layers
    nbefore = 3;
  }
  dfn.vkCmdResetQueryPool(command_buffer, s.d2_qp, slot * 2, 2);  // D2's own T0
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.d2_qp, slot * 2);
  dfn.vkCmdPipelineBarrier(command_buffer,
                           tex_sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, nbefore, before.data());
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe);  // (P2's, bound again explicitly)
  for (uint32_t kind = 0; kind < (win_verify ? 1u : kinds); ++kind)
    for (uint32_t eye = 0; eye < 2; ++eye) {
      const uint32_t w = kind ? meta.b_w : src_w, h = kind ? meta.b_h : src_h;
      const int32_t push[8] = {int32_t(w), int32_t(h), 0, 0, int32_t(t2.width), int32_t(t2.height), int32_t(eye), 0};
      dfn.vkCmdPushConstants(command_buffer, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1,
                                  &s.d2_sets[slot][kind][eye], 0, nullptr);
      dfn.vkCmdDispatch(command_buffer, (t2.width + 7) / 8, (t2.height + 7) / 8, 1);
    }
  if (win_verify) [[unlikely]]  // APPSW_WIN: view b = P2's windowed dispatch of this frame, target b
    AppswRecWinDispatch(s, vulkan_device, command_buffer, targets[1], s.d2_sets[slot][1], s.win_rect, src_w, src_h,
                        t2.width, t2.height);
  std::array<VkImageMemoryBarrier, 3> after = before;
  for (uint32_t k = 0; k < 2; ++k) {
    after[k].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    after[k].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    after[k].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    after[k].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  }
  if (tex) {
    after[2].oldLayout = tex_read;
    after[2].newLayout = tex_from;
    after[2].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    after[2].dstAccessMask = tex_sync.access;
  }
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           tex_sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, nbefore,
                           after.data());
  // Readback: a (layers 0, 1) then b (layers 0, 1), w * h floats each, into the slot's buffer (b stays as it was
  // written - UNDEFINED content - when 822 was not found: flags_b 0, quest_xr writes no depth2 file then).
  const VkBuffer buffer = reinterpret_cast<VkBuffer>(uintptr_t(t2.buffer));
  for (uint32_t k = 0; k < 2; ++k) {
    VkBufferImageCopy region{};
    region.bufferOffset = VkDeviceSize(k) * 2 * t2.width * t2.height * 4;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2};
    region.imageExtent = {t2.width, t2.height, 1};
    dfn.vkCmdCopyImageToBuffer(command_buffer, targets[k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
  }
  VkBufferMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = buffer;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                           &host, 0, nullptr);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.d2_qp, slot * 2 + 1);  // D2's T1
  s.d2_ts[slot] = 1;
  s.d2_pending[slot] = 1;
  quest_xr::AppswDepth2Recorded(slot, meta);
}
