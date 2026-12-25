// OCCL 1224 (gta4_quest_occl, default 2): the recorder's part. Right after AppSW P2's downsample
// (quest/xr/xr_appsw_rec.inc AppswRecRecord, the small depth target still in GENERAL) one small compute pass per eye
// folds the target into occluder tiles (occl_tiles.comp) in a host-visible buffer; at the slot's fence the tiles go to
// the title (quest_xr::OcclPublish, tag = the submitted frame). Mode 1 also copies the whole small target on every 8th
// frame (the title's oracle). Included by graphics_system.cpp inside namespace rex::graphics::gta4_native (after
// hiz_rec.inc).
//
// Off: OcclLatch is one relaxed load per frame; AppswRecRecord and the Present test occl_on_; no Vulkan object exists.
// Fail closed: every refusal skips the frame (the title then ages out and shows everything): no P2 target this frame
// (AppSW off / tripped), P2 read d810 instead of 822 (its glass and particles would be occluders), no right-eye twin,
// size, windows unknown, slot busy, tripped, init, stereo_async, no frame token.
// GPU safety: own timestamps; one pass > gta4_quest_occl_trip_us (1000) or 3 in a row > 60 % of it -> off for the launch;
// the shader has fixed loops (6 x 9 loads twice per tile).

struct Gta4NativeGraphicsSystem::OcclRecState {
  bool tried = false, ok = false;
  quest_hiz::TripGuard trip;
  const ui::vulkan::VulkanDevice* device = nullptr;
  VkShaderModule cs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2] = {};  // per frame slot (one target view, one buffer: the eye is in the push constants)
  VkQueryPool qp = VK_NULL_HANDLE;
  double tick_ns = 0.0;
  uint64_t mask = ~0ull;
  NativeUploadBuffer buf;    // [slot][eye] x kMaxNodes nodes
  NativeUploadBuffer truth;  // mode 1: [slot] x (left, right) texels; made on the first sampled frame
  uint32_t truth_texels = 0;  // per eye
  bool truth_failed = false;
  bool coherent = false, truth_coherent = false;
  quest_hiz::SlotGen gen[2];
  struct Meta {
    uint32_t tag = 0, w = 0, h = 0, tw = 0, th = 0;
    quest_occl::IRect win[2];
    bool whole = false, truth = false;
  } meta[2];
};

bool Gta4NativeGraphicsSystem::OcclInit() {
  OcclRecState& s = *occl_rec_;
  s.tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vd) return false;
  s.device = vd;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("occl: tile pass refused at init: {} (gta4_quest_occl hides nothing)", why));
    return false;
  };
  {
    const auto& ifn = vd->vulkan_instance()->functions();
    VkPhysicalDeviceProperties props{};
    ifn.vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
    uint32_t families = 0;
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, nullptr);
    std::vector<VkQueueFamilyProperties> family(families);
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, family.data());
    const uint32_t f = vd->queue_family_native_offscreen();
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
  if (!::quest_nd::kOcclSpvValid) return refuse("no SPIR-V");
  s.cs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kOcclTilesCsSpv, sizeof(::quest_nd::kOcclTilesCsSpv));
  if (!s.cs) return refuse("shader module");
  std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
  for (uint32_t b = 0; b < 2; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    bindings[b].descriptorCount = 1;
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout) != VK_SUCCESS) {
    s.set_layout = VK_NULL_HANDLE;
    return refuse("set layout");
  }
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &s.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.layout) != VK_SUCCESS) {
    s.layout = VK_NULL_HANDLE;
    return refuse("pipeline layout");
  }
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
  const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 2;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS) {
    s.pool = VK_NULL_HANDLE;
    return refuse("descriptor pool");
  }
  const VkDescriptorSetLayout layouts[2] = {s.set_layout, s.set_layout};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = s.pool;
  allocate.descriptorSetCount = 2;
  allocate.pSetLayouts = layouts;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, s.sets) != VK_SUCCESS) return refuse("descriptor sets");
  if (!CreateNativeUploadBuffer(VkDeviceSize(4) * quest_occl::kMaxNodes * sizeof(quest_occl::Node), s.buf, true) ||
      !s.buf.mapping) {
    s.buf = NativeUploadBuffer{};
    return refuse("readback buffer");
  }
  s.coherent = (vd->memory_types().host_coherent & (1u << s.buf.memory_type)) != 0;
  s.ok = true;
  NdLog(fmt::format("occl: tile pass ready ({}x{} texels per tile, timestamps {:.2f} ns, coherent {}, trip {} us once / "
                    "60 % of it x 3)",
                    quest_occl::kTile, quest_occl::kTile, s.tick_ns, s.coherent,
                    quest_occl::TripOf(quest_xr::OcclTripUs()).once_ns / 1000));
  return true;
}

// RecordNativeFrame start (after AppswRecLatch): one relaxed load while off.
void Gta4NativeGraphicsSystem::OcclLatch(uint32_t submitted_frame) {
  occl_on_ = quest_xr::OcclMode();
  if (!occl_on_) [[likely]] return;
  if (!occl_rec_) occl_rec_ = std::make_shared<OcclRecState>();
  occl_tag_ = submitted_frame;
  occl_seen_ = false;
}

// AppswRecRecord, after P2's dispatch and T1, before the target leaves GENERAL (only while occl_on_). flags: the frame's
// TagGuestDepth flags (both eyes? 822?); win_rect: APPSW_WIN's rectangle when only it was written (null: all).
void Gta4NativeGraphicsSystem::OcclRecord(VkCommandBuffer command_buffer, VkImage target, VkImageView target_view,
                                          uint32_t w, uint32_t h, uint32_t flags, const int32_t* win_rect) {
  occl_seen_ = true;
  OcclRecState& s = *occl_rec_;
  const auto refuse = [](uint32_t why) { quest_xr::OcclRecNote(false, why); };
  if (s.trip.tripped) return refuse(quest_occl::kRTripped);
#if REX_PLATFORM_ANDROID
  {  // (as HizRecord: with stereo_async the right eye's replay could land inside the timestamp pair)
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.stereo_async", text) > 0 && text[0] == '1') return refuse(quest_occl::kRAsync);
  }
#endif
  if (!s.tried) OcclInit();
  if (!s.ok) return refuse(quest_occl::kRInit);
  if (!(flags & kAppswRecRight)) return refuse(quest_occl::kRMono);
  if (!(flags & quest_census::kDepth822Flag)) return refuse(quest_occl::kRNo822);
  const uint32_t slot = active_frame_slot_ & 1u;
  if (active_frame_slot_ >= frame_context_tokens_.size() || !frame_context_tokens_[active_frame_slot_])
    return refuse(quest_occl::kRNoToken);
  const uint64_t gen = frame_context_tokens_[active_frame_slot_]->generation;
  switch (quest_hiz::OnSlotRecord(s.gen[slot], gen)) {
    case quest_hiz::SlotRecord::kBusy: return refuse(quest_occl::kRSlotBusy);
    case quest_hiz::SlotRecord::kStaleCleared: refuse(quest_occl::kRStale); break;
    case quest_hiz::SlotRecord::kFree: break;
  }
  OcclRecState::Meta& m = s.meta[slot];
  m = {};
  m.tag = occl_tag_, m.w = w, m.h = h;
  m.tw = (w + quest_occl::kTile - 1) / quest_occl::kTile, m.th = (h + quest_occl::kTile - 1) / quest_occl::kTile;
  if (w < 32 || h < 32 || m.tw > quest_occl::kMaxTiles || m.th > quest_occl::kMaxTiles) return refuse(quest_occl::kRSize);
  // The windows of the FRAME (as HizRecord): what lies outside them was not drawn this frame.
  const uint32_t wbits = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr);
  m.whole = !(wbits & 1u) || (wbits & 2u);
  float clip_offset[4] = {}, frac[2][4] = {{0, 0, 1, 1}, {0, 0, 1, 1}};
  if (!m.whole) {
    bool known = false;
#if REX_PLATFORM_ANDROID
    known = quest_stereo::NdEyeClipInfo(clip_offset, frac[0], frac[1]);
#endif
    if (!known) return refuse(quest_occl::kRWindow);
  }
  (void)clip_offset;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    m.win[eye] = quest_occl::WindowTexels(frac[eye], w, h);
    if (win_rect)
      m.win[eye] = quest_occl::Cut(m.win[eye], {win_rect[eye * 4], win_rect[eye * 4 + 1], win_rect[eye * 4 + 2],
                                                win_rect[eye * 4 + 3]});
    if (m.win[eye].Empty()) return refuse(quest_occl::kRWindow);
  }
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  m.truth = occl_on_ == 1 && occl_tag_ % quest_occl::kTruthEvery == 0 && !s.truth_failed;
  if (m.truth && !s.truth_texels) {
    if (CreateNativeUploadBuffer(VkDeviceSize(4) * w * h * sizeof(float), s.truth, true) && s.truth.mapping) {
      s.truth_texels = w * h;
      s.truth_coherent = (s.device->memory_types().host_coherent & (1u << s.truth.memory_type)) != 0;
    } else {
      s.truth = NativeUploadBuffer{};
      s.truth_failed = true;
      NdLog("occl: the oracle's readback buffer failed (mode 1 has no oracle this launch)");
    }
  }
  if (m.truth && s.truth_texels != w * h) m.truth = false;
  const VkDescriptorImageInfo src{VK_NULL_HANDLE, target_view, VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorBufferInfo dst{s.buf.buffer, 0, VK_WHOLE_SIZE};
  std::array<VkWriteDescriptorSet, 2> writes{};
  for (uint32_t b = 0; b < 2; ++b) {
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = s.sets[slot];
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = b ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  }
  writes[0].pImageInfo = &src;
  writes[1].pBufferInfo = &dst;
  dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  VkImageMemoryBarrier read{};  // P2's writes -> this pass (and the oracle's copy); the layout stays GENERAL
  read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  read.srcQueueFamilyIndex = read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  read.image = target;
  read.oldLayout = read.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | (m.truth ? VkAccessFlags(VK_ACCESS_TRANSFER_READ_BIT) : 0u);
  read.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2);
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                               (m.truth ? VkPipelineStageFlags(VK_PIPELINE_STAGE_TRANSFER_BIT) : 0u),
                           0, 0, nullptr, 0, nullptr, 1, &read);
  dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1, &s.sets[slot], 0, nullptr);
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const quest_occl::IRect& r = m.win[eye];
    const int32_t push[8] = {int32_t(m.tw), int32_t(m.th), int32_t(eye), int32_t((slot * 2 + eye) * quest_occl::kMaxNodes),
                             r.x0, r.y0, r.x1, r.y1};
    dfn.vkCmdPushConstants(command_buffer, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
    dfn.vkCmdDispatch(command_buffer, (m.tw + 7) / 8, (m.th + 7) / 8, 1);
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
  std::array<VkBufferMemoryBarrier, 2> host{};
  for (auto& b : host) {
    b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.size = VK_WHOLE_SIZE;
  }
  host[0].buffer = s.buf.buffer;
  host[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  if (m.truth) {  // (after T1: the copy is the oracle's price, not the pass')
    VkBufferImageCopy region{};
    region.bufferOffset = VkDeviceSize(slot) * 2 * w * h * sizeof(float);
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2};
    region.imageExtent = {w, h, 1};
    dfn.vkCmdCopyImageToBuffer(command_buffer, target, VK_IMAGE_LAYOUT_GENERAL, s.truth.buffer, 1, &region);
    host[1].buffer = s.truth.buffer;
    host[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  }
  // (COMPUTE in dst: P2's own barrier out of GENERAL starts at COMPUTE_SHADER and so waits for the copy's read too)
  dfn.vkCmdPipelineBarrier(command_buffer,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                               (m.truth ? VkPipelineStageFlags(VK_PIPELINE_STAGE_TRANSFER_BIT) : 0u),
                           VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                           m.truth ? 2u : 1u, host.data(), 0, nullptr);
  s.gen[slot] = quest_hiz::SlotGen{true, gen};
  quest_xr::OcclRecNote(true, 0);
}

// The Present after AppswRecRecord (only while occl_on_): a frame without a P2 target is counted.
void Gta4NativeGraphicsSystem::OcclFrameEnd() {
  if (!occl_seen_) quest_xr::OcclRecNote(false, quest_occl::kRNoTarget);
}

// CompleteNativeFrameSlot (the slot's fence signalled): GPU time, trip, the tiles -> the title.
void Gta4NativeGraphicsSystem::OcclOnSlotCompleted(uint32_t slot) {
  if (!occl_rec_ || slot >= 2) [[likely]] return;
  OcclRecState& s = *occl_rec_;
  if (!s.ok) return;
  const auto& token = frame_context_tokens_[slot];
  const quest_hiz::SlotVerdict verdict =
      quest_hiz::OnSlotFence(s.gen[slot], token.has_value(), token ? token->generation : 0);
  if (verdict == quest_hiz::SlotVerdict::kNone) return;
  if (verdict == quest_hiz::SlotVerdict::kStale) return quest_xr::OcclRecNote(false, quest_occl::kRStale);
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  uint64_t ts[2] = {};
  if (dfn.vkGetQueryPoolResults(device, s.qp, slot * 2, 2, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) !=
      VK_SUCCESS)
    return quest_xr::OcclRecNote(false, quest_occl::kRNoTs);
  const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
  quest_xr::OcclRecGpu(ns);
  const quest_hiz::TripLimits limits = quest_occl::TripOf(quest_xr::OcclTripUs());
  if (s.trip.Step(ns, limits)) {
    quest_xr::OcclRecTripped();
    NdLog(fmt::format("occl: tile pass TRIPPED: {:.3f} ms ({} slow in a row; limits {:.3f} ms once / {:.3f} ms x {}); off "
                      "for this launch (nothing is hidden without new tiles)",
                      double(ns) * 1e-6, s.trip.slow, double(limits.once_ns) * 1e-6, double(limits.slow_ns) * 1e-6,
                      limits.run));
  }
  const auto invalidate = [&](const NativeUploadBuffer& b) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = b.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkInvalidateMappedMemoryRanges(device, 1, &range);
  };
  if (!s.coherent) invalidate(s.buf);
  const OcclRecState::Meta& m = s.meta[slot];
  if (quest_occl::TileFrame* out = quest_xr::OcclFree()) {
    out->tag = m.tag, out->w = m.w, out->h = m.h, out->tw = m.tw, out->th = m.th, out->whole = m.whole;
    for (uint32_t eye = 0; eye < 2; ++eye) {
      out->win[eye] = m.win[eye];
      std::memcpy(out->node[eye],
                  s.buf.mapping + size_t(slot * 2 + eye) * quest_occl::kMaxNodes * sizeof(quest_occl::Node),
                  size_t(m.tw) * m.th * sizeof(quest_occl::Node));
    }
    quest_xr::OcclPublish(out);
  }
  if (m.truth) [[unlikely]] {
    if (!s.truth_coherent) invalidate(s.truth);
    const float* t = reinterpret_cast<const float*>(s.truth.mapping) + size_t(slot) * 2 * m.w * m.h;
    quest_xr::OcclTruthPublish(m.tag, m.w, m.h, m.win, t, t + size_t(m.w) * m.h);
  }
}

// Device teardown (next to HizRelease).
void Gta4NativeGraphicsSystem::OcclRelease() {
  occl_on_ = 0;
  if (!occl_rec_) return;
  OcclRecState& s = *occl_rec_;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);  // (frees the sets)
    if (s.pipe) dfn.vkDestroyPipeline(device, s.pipe, nullptr);
    if (s.layout) dfn.vkDestroyPipelineLayout(device, s.layout, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout, nullptr);
    if (s.cs) dfn.vkDestroyShaderModule(device, s.cs, nullptr);
    if (s.qp) dfn.vkDestroyQueryPool(device, s.qp, nullptr);
  }
  if (s.buf.buffer || s.buf.memory) DestroyNativeUploadBuffer(s.buf);
  if (s.truth.buffer || s.truth.memory) DestroyNativeUploadBuffer(s.truth);
  occl_rec_.reset();
}
