// TAA DIRECT (pure logic nd_taa_direct_logic.h, host test quest/deferred/tests/nd_taa_direct_tests.cpp; shaders
// quest/deferred/shaders/nd_taa_direct.{vert,frag} -> header nd_taa_direct_spv.h by
// quest/tools/taa_direct/build_taa_direct_shaders.sh). Included by nd_taa.inc after its cvars, before TaaState (which
// holds one TaaDirectGpu). Free functions only: no graphics_system.h declaration.
//
// gta4_quest_taa_direct (hot reload; setprop debug.gta4.taa_direct 0 / 1 overrides it, read every 64th frame with the
// other TAA props): 0 (default) = today's LITE apply byte for byte (one cvar load per LITE frame, no Vulkan object);
// 1 = on frames NdTaaDirectDecide accepts, the resolve skips the apply image and TaaAtCommand draws the history's rgb
// into the target in one own scope (TaaDirectDraw). Every refusal runs today's store + blit for the whole frame.
//
// O-TD (gta4_quest_taa_direct_oracle N, default 0 = off): every N-th direct frame the resolve ALSO stores the apply
// image (the legacy reference), and after the direct draw the target, the apply image and the history slot are read
// back over the rectangle for both eyes (the right eye's twins via quest_stereo::RightEye); TaaOnSlotCompleted compares
// all four channels (NdTaaDirectCompare / Judge: PASS / FAIL / VACUOUS, with the shift and history-alpha controls) and
// logs "taa-direct-oracle eye=L|R ...".
//
// Hang guard: NdTaaDirectTrip on TAA LITE's T0..T1 sample of frames the direct path ran (its left scope lies inside
// the bracket; the right scope too unless the right eye is async): one sample > gta4_quest_taa_direct_trip_ms (100 ms)
// or 3 counted samples in a row > max(16 ms, 3 x their running median) -> the direct path off (today's path back, TAA
// stays on) until the switch goes 0 -> 1. The first 8 direct frames after the switch-on and after any gap (loading,
// refusals, > 250 ms wall clock: pause / focus loss / Guardian) are exempt from the slow rule (the LITE trip's lesson).
// The draw itself is one triangle: no loop.
//
// Log (logcat GTA4ND, in the 5 s TAA window, a separate line so the "taa mode=" columns stay as they are):
// "taa-direct on=0|1|2 frames=N direct=N ceiling=N oracle=N/pass/fail/vac skips=N refused[why:n,..] fov_late=N
// trip=0|slow|hard/trips/ms limit ..ms hard ..ms exempt=N pipe=-|ok|fail" (refused: only non-zero reasons).
// Switch 2 = the measurement arm (kNdTaaDirectCeiling): no apply of any kind on the frames direct would take.

REXCVAR_DEFINE_UINT32(gta4_quest_taa_direct, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA DIRECT: 1 = TAA LITE's apply as one masked (R|G|B) draw of the history into the target "
                      "(no apply image, no blit; RGBA8 targets only, every other case runs the legacy apply). 0 = the "
                      "legacy apply image + blit (default). 2 = MEASUREMENT ARM only (no AA in the picture): on the same "
                      "frames no apply at all, SHARPEN AUTO kept as with TAA applied (the apply's cost ceiling)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_direct_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA DIRECT oracle O-TD: every N-th direct frame also store the legacy apply image and compare "
                      "the target after the direct draw against it, both eyes, RGBA (0 = off)")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_direct_trip_ms, 100.0, "GTA IV/Graphics/Native Renderer",
                      "TAA DIRECT hang guard, the hard limit: one LITE GPU sample above this (ms, 20..500) on a direct "
                      "frame switches the direct path off (legacy apply back) until it is switched 0 -> 1 (the slow rule: "
                      "3 counted samples in a row above max(16 ms, 3 x their median), warm-up / gap frames exempt)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(VK_FORMAT_R8G8B8A8_UNORM == kNdTaaDirectVkR8G8B8A8Unorm, "nd_taa_direct_logic.h: the RGBA8 code");

namespace {
struct TaaDirectGpu {
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool tried = false, ok = false;
  VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2] = {};  // [frame slot & 1]: binding 0 = this frame's history slot (the stereo layer clones it)
  int prop = -1;                 // debug.gta4.taa_direct (-1 unset)
  uint32_t cvar_prev = 0;
  bool hgate_read = false, hgate = false;  // debug.gta4.xr_hgate (read once, the first frame the switch is on)
  NdTaaDirectTrip trip;
  uint8_t ts_direct[2] = {};  // the slot's T0..T1 bracket held a direct draw (the trip's samples): 1 counted, 2 exempt
  uint64_t fov_late = 0;      // a direct scope took a post rate map although no hint was pending (nothing drawn)
  // the 5 s window
  uint64_t frames = 0;   // LITE frames that reached the decision with the switch on
  uint64_t direct = 0;   // direct draws recorded
  uint64_t ceiling = 0;  // measurement-arm frames (switch 2): no apply of any kind
  uint64_t direct_total = 0;  // (the oracle's sampling counter: the launch)
  std::array<uint64_t, kNdTaaDRCount> refused{};
  uint64_t oracle_v[kNdTaaDVCount] = {};
  uint64_t oracle_skips = 0;
  uint32_t logs = 0;
  // O-TD readback: [eye][E, A, H] parts of `part` bytes each
  struct Oracle {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0, part = 0;
    bool coherent = false;
    bool pending = false;
    uint32_t slot = 0, w = 0, h = 0, eyes = 0;
    int32_t x0 = 0, y0 = 0;
    uint64_t frame = 0;
  } oracle;
};

// The module, layouts, pipeline and the two sets (once per device; a failure stays: refused[pipe]).
bool TaaDirectEnsure(TaaDirectGpu& g, const ui::vulkan::VulkanDevice* vd, VkPipelineCache cache) {
  if (g.tried) return g.ok;
  g.tried = true;
  g.device = vd;
  if (!vd || !::quest_nd::kNdTaaDirectSpvValid) return false;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  g.vs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaDirectVsSpv, sizeof(::quest_nd::kNdTaaDirectVsSpv));
  g.fs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaDirectFsSpv, sizeof(::quest_nd::kNdTaaDirectFsSpv));
  if (!g.vs || !g.fs) {
    NdLog("taa-direct: shader modules FAILED");
    return false;
  }
  VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  sl.bindingCount = 1;
  sl.pBindings = &b;
  if (dfn.vkCreateDescriptorSetLayout(device, &sl, nullptr, &g.set_layout) != VK_SUCCESS) {
    g.set_layout = VK_NULL_HANDLE;
    return false;
  }
  VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pl.setLayoutCount = 1;
  pl.pSetLayouts = &g.set_layout;
  if (dfn.vkCreatePipelineLayout(device, &pl, nullptr, &g.layout) != VK_SUCCESS) {
    g.layout = VK_NULL_HANDLE;
    return false;
  }
  VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
  VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pi.maxSets = 2;
  pi.poolSizeCount = 1;
  pi.pPoolSizes = &ps;
  if (dfn.vkCreateDescriptorPool(device, &pi, nullptr, &g.pool) != VK_SUCCESS) {
    g.pool = VK_NULL_HANDLE;
    return false;
  }
  const VkDescriptorSetLayout layouts[2] = {g.set_layout, g.set_layout};
  VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool = g.pool;
  ai.descriptorSetCount = 2;
  ai.pSetLayouts = layouts;
  if (dfn.vkAllocateDescriptorSets(device, &ai, g.sets) != VK_SUCCESS) {
    g.sets[0] = g.sets[1] = VK_NULL_HANDLE;
    return false;
  }
  VkPipelineShaderStageCreateInfo st[2]{};
  for (int i = 0; i < 2; ++i) {
    st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    st[i].module = i ? g.fs : g.vs;
    st[i].pName = "main";
  }
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vps.viewportCount = vps.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  // no blend; rgb only: the target's alpha (the scene's, read by the HUD's DST_ALPHA blends) is never written
  VkPipelineColorBlendAttachmentState cba{};
  cba.blendEnable = VK_FALSE;
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
  VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cbs.attachmentCount = 1;
  cbs.pAttachments = &cba;
  const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount = 2;
  dy.pDynamicStates = dyn;
  const VkFormat color = VK_FORMAT_R8G8B8A8_UNORM;
  VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  ri.colorAttachmentCount = 1;
  ri.pColorAttachmentFormats = &color;
  VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gi.pNext = &ri;
  gi.stageCount = 2;
  gi.pStages = st;
  gi.pVertexInputState = &vi;
  gi.pInputAssemblyState = &ia;
  gi.pViewportState = &vps;
  gi.pRasterizationState = &rs;
  gi.pMultisampleState = &ms;
  gi.pDepthStencilState = &ds;
  gi.pColorBlendState = &cbs;
  gi.pDynamicState = &dy;
  gi.layout = g.layout;
  const VkResult r = dfn.vkCreateGraphicsPipelines(device, cache, 1, &gi, nullptr, &g.pipe);
  if (r != VK_SUCCESS || !g.pipe) {
    if (g.pipe) dfn.vkDestroyPipeline(device, g.pipe, nullptr);
    g.pipe = VK_NULL_HANDLE;
  }
  g.ok = g.pipe != VK_NULL_HANDLE;
  NdLog(fmt::format("taa-direct: pipeline {} (vk {}; vs {} words, fs {} words)", g.ok ? "created" : "FAILED", int(r),
                    sizeof(::quest_nd::kNdTaaDirectVsSpv) / 4, sizeof(::quest_nd::kNdTaaDirectFsSpv) / 4));
  return g.ok;
}

// The direct apply (outside every scope; the target in COLOR_ATTACHMENT_OPTIMAL, the history slot written this frame in
// SHADER_READ_ONLY): one scope LOAD / STORE over the rectangle, one triangle. Returns false when the scope took a post
// foveation rate map (nothing drawn: fov_late; the caller trips the direct path). A pending post hint is refused before
// (NdTaaDirectDecide kNdTaaDRFov), so this needs a rate map the renderer did not hint: must never happen.
bool TaaDirectDraw(TaaDirectGpu& g, VkCommandBuffer cb, uint32_t slot, VkSampler nearest, VkImageView hist_view,
                   VkImageView target_view, uint32_t width, uint32_t height, const NdTaaRect& rect) {
  const auto& dfn = g.device->functions();
  const VkDescriptorSet set = g.sets[slot & 1u];
  const VkDescriptorImageInfo img{nearest, hist_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  wr.dstSet = set;
  wr.dstBinding = 0;
  wr.descriptorCount = 1;
  wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  wr.pImageInfo = &img;
  dfn.vkUpdateDescriptorSets(g.device->device(), 1, &wr, 0, nullptr);
  VkRenderingAttachmentInfo col{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  col.imageView = target_view;
  col.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  col.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  col.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  const VkRect2D area{{rect.x0, rect.y0}, {uint32_t(rect.x1 - rect.x0), uint32_t(rect.y1 - rect.y0)}};
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = area;
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &col;
  dfn.vkCmdBeginRendering(cb, &info);
  int level = 0;
#if REX_PLATFORM_ANDROID
  float inner = 0.0f;
  uint32_t texel = 0;
  level = quest_stereo::NdVrsPostScope(cb, &inner, &texel);
#endif
  if (level > 0) {  // (no depth -> FoveationFor gives none; only a stray one-shot post hint could) - 1x1 or nothing
    dfn.vkCmdEndRendering(cb);
    return false;
  }
  dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipe);
  dfn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
  const VkViewport vp{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
  dfn.vkCmdSetViewport(cb, 0, 1, &vp);
  dfn.vkCmdSetScissor(cb, 0, 1, &area);
  dfn.vkCmdDraw(cb, 3, 1, 0, 0);
  dfn.vkCmdEndRendering(cb);
  return true;
}

// O-TD's readback buffer (host-visible, readback memory), grown to `need`.
bool TaaDirectOracleBuffer(TaaDirectGpu& g, VkDeviceSize need) {
  TaaDirectGpu::Oracle& o = g.oracle;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  if (o.buffer && o.capacity >= need) return true;
  if (o.buffer) {
    if (o.mapping) dfn.vkUnmapMemory(device, o.memory);
    dfn.vkDestroyBuffer(device, o.buffer, nullptr);
    dfn.vkFreeMemory(device, o.memory, nullptr);
    o = TaaDirectGpu::Oracle{};
  }
  uint32_t type = 0;
  if (!ui::vulkan::util::CreateDedicatedAllocationBuffer(g.device, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                         ui::vulkan::util::MemoryPurpose::kReadback, o.buffer,
                                                         o.memory, &type)) {
    o = TaaDirectGpu::Oracle{};
    return false;
  }
  void* map = nullptr;
  if (dfn.vkMapMemory(device, o.memory, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS || !map) {
    dfn.vkDestroyBuffer(device, o.buffer, nullptr);
    dfn.vkFreeMemory(device, o.memory, nullptr);
    o = TaaDirectGpu::Oracle{};
    return false;
  }
  o.mapping = static_cast<uint8_t*>(map);
  o.capacity = need;
  o.coherent = (g.device->memory_types().host_coherent & (1u << type)) != 0;
  return true;
}

// O-TD's copies (the three images in TRANSFER_SRC_OPTIMAL; the right eye's queue flushed by the caller's global
// barrier): [eye][E, A, H] over the rectangle, then the HOST barrier.
void TaaDirectOracleCopy(TaaDirectGpu& g, VkCommandBuffer cb, const VkImage images[3], uint32_t eyes,
                         const NdTaaRect& rect, uint32_t slot, uint64_t frame) {
  TaaDirectGpu::Oracle& o = g.oracle;
  const auto& dfn = g.device->functions();
  const uint32_t w = uint32_t(rect.x1 - rect.x0), h = uint32_t(rect.y1 - rect.y0);
  o.eyes = 0;
  for (uint32_t e = 0; e < eyes; ++e) {
    VkImage src[3] = {images[0], images[1], images[2]};
    uint32_t layer[3] = {0, 0, 0};
    bool ok = true;
    for (uint32_t i = 0; i < 3 && e == 1; ++i) {
#if REX_PLATFORM_ANDROID
      src[i] = quest_stereo::RightEye(images[i], &layer[i]);
#else
      src[i] = VK_NULL_HANDLE;
#endif
      ok = ok && src[i];
    }
    if (!ok) continue;
    for (uint32_t i = 0; i < 3; ++i) {
      VkBufferImageCopy copy{};
      copy.bufferOffset = (e * 3 + i) * o.part;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer[i], 1};
      copy.imageOffset = {rect.x0, rect.y0, 0};
      copy.imageExtent = {w, h, 1};
      dfn.vkCmdCopyImageToBuffer(cb, src[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer, 1, &copy);
    }
    o.eyes |= 1u << e;
  }
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0,
                           nullptr);
  o.pending = o.eyes != 0;
  o.slot = slot;
  o.w = w;
  o.h = h;
  o.x0 = rect.x0;
  o.y0 = rect.y0;
  o.frame = frame;
}

// The slot's fence signalled: O-TD's compare per eye, and the trip's sample.
void TaaDirectOnSlotCompleted(TaaDirectGpu& g, uint32_t slot, uint64_t frame_now) {
  TaaDirectGpu::Oracle& o = g.oracle;
  if (!o.pending || slot != o.slot || !o.mapping || frame_now == o.frame || !g.device) return;
  o.pending = false;
  if (!o.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = o.memory;
    range.size = VK_WHOLE_SIZE;
    g.device->functions().vkInvalidateMappedMemoryRanges(g.device->device(), 1, &range);
  }
  for (uint32_t e = 0; e < 2; ++e) {
    if (!(o.eyes & (1u << e))) continue;
    const uint8_t* E = o.mapping + (e * 3 + 0) * o.part;
    const uint8_t* A = o.mapping + (e * 3 + 1) * o.part;
    const uint8_t* H = o.mapping + (e * 3 + 2) * o.part;
    const NdTaaDirectCmp c = NdTaaDirectCompare(E, A, H, o.w, o.h, o.w * 4);
    const uint32_t v = NdTaaDirectJudge(c);
    ++g.oracle_v[v];
    NdLog(fmt::format("taa-direct-oracle eye={} rect={},{}+{}x{} n={} d_rgb={} d_a={} d_hist={} max={} first={},{} "
                      "ctl[shift={} alpha_hist={}] verdict={}",
                      e ? "R" : "L", o.x0, o.y0, o.w, o.h, c.n, c.d_rgb, c.d_a, c.d_hist, c.max_d,
                      c.first_x < 0 ? -1 : c.first_x + o.x0, c.first_y < 0 ? -1 : c.first_y + o.y0, c.shift,
                      c.alpha_hist, kNdTaaDVNames[v]));
  }
}

// The 5 s line (only when the switch was on in the window or something was counted), then the window reset.
void TaaDirectReport(TaaDirectGpu& g, uint32_t on) {
  bool any = g.frames || g.direct || g.ceiling || g.fov_late;
  for (uint64_t r : g.refused) any = any || r;
  if (any || on) {
    std::string line = fmt::format("taa-direct on={} frames={} direct={} ceiling={} oracle={}/{}/{}/{} skips={} refused[",
                                   on, g.frames, g.direct, g.ceiling, g.oracle_v[0] + g.oracle_v[1] + g.oracle_v[2],
                                   g.oracle_v[0], g.oracle_v[1], g.oracle_v[2], g.oracle_skips);
    for (uint32_t k = 0; k < kNdTaaDRCount; ++k)
      if (g.refused[k]) line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", kNdTaaDRNames[k], g.refused[k]);
    line += fmt::format("] fov_late={} trip={}/{}/{:.2f}ms limit {:.1f}ms hard {:.0f}ms exempt={} pipe={}", g.fov_late,
                        g.trip.tripped ? (g.trip.hard ? "hard" : "slow") : "0", g.trip.trips,
                        double(g.trip.trip_ns) * 1e-6, double(g.trip.Limit()) * 1e-6, double(g.trip.hard_ns) * 1e-6,
                        g.trip.exempt, !g.tried ? "-" : g.ok ? "ok" : "fail");
    NdLog(line);
  }
  g.frames = g.direct = g.ceiling = g.oracle_skips = g.fov_late = g.trip.exempt = 0;
  g.refused.fill(0);
  g.oracle_v[0] = g.oracle_v[1] = g.oracle_v[2] = 0;
}

void TaaDirectRelease(TaaDirectGpu& g) {
  if (!g.device) return;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  TaaDirectGpu::Oracle& o = g.oracle;
  if (o.buffer) {
    if (o.mapping) dfn.vkUnmapMemory(device, o.memory);
    dfn.vkDestroyBuffer(device, o.buffer, nullptr);
    dfn.vkFreeMemory(device, o.memory, nullptr);
  }
  if (g.pipe) dfn.vkDestroyPipeline(device, g.pipe, nullptr);
  if (g.pool) dfn.vkDestroyDescriptorPool(device, g.pool, nullptr);
  if (g.layout) dfn.vkDestroyPipelineLayout(device, g.layout, nullptr);
  if (g.set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.set_layout, nullptr);
  if (g.vs) dfn.vkDestroyShaderModule(device, g.vs, nullptr);
  if (g.fs) dfn.vkDestroyShaderModule(device, g.fs, nullptr);
  g = TaaDirectGpu{};
}
}  // namespace
