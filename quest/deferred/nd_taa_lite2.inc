// TAA LITE2 (gta4_quest_taa 4): the GPU objects of the mode - the fragment pipeline (the full-screen VS +
// nd_taa_lite2.comp -DND_TAA_L2_FRAG, fp32 / fp16 by the constant_id 0 as LITE), the sets, the 2-layer RGBA8 history (a
// NON-eye image: layer = eye) and the RGBA8 apply EYE image of the fallback form - and the one draw per eye. The record
// itself is nd_taa.inc TaaAtCommand's "TAA LITE2" block (the barriers' order is the stereo layer's rule: eye images
// first, then the non-eye history barrier = the one right-eye flush, then the draws).
// Created together on the first mode-4 frame (51 MB at 1440 x 1488: 2 x 2 layers x 8.6 MB + the apply image and its
// twin); released together kTaaReleaseAfterOff recorded frames after mode 4 stopped (no separate timer for the apply
// image). A failure of the objects is final for the launch (refused res).
namespace {
struct TaaLite2Gpu {
  const ui::vulkan::VulkanDevice* device = nullptr;
  VkPipelineCache cache = VK_NULL_HANDLE;
  // pipelines (once per launch)
  bool tried = false, ok = false;
  VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe[2] = {};  // fp32, fp16 (null: the fp32 one runs, as LITE)
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2] = {};  // [frame slot][eye]
  bool push_checked = false, push_ok = true;  // maxPushConstantsSize >= 192 (else mode 4 runs as 3: logged once)
  // resources (at the eye size)
  uint32_t width = 0, height = 0;
  bool res_failed = false, cleared = false;
  VkImage hist[2] = {};
  VkDeviceMemory hist_mem[2] = {};
  VkImageView hist_view[2][2] = {};  // [slot][eye] (layer e)
  VkImage apply = VK_NULL_HANDLE;    // the fallback form's location 1 (an eye image: its twin = the right eye's)
  VkDeviceMemory apply_mem = VK_NULL_HANDLE;
  VkImageView apply_view = VK_NULL_HANDLE;
  uint32_t unused = 0;     // recorded frames mode 4 went unused (the family release rule)
  NdTaaRect written[2]{};  // the rectangle each history slot was last written over
  NdTaaArea area;          // LITE2's own rectangle memory (window n 70 % area unions)
  uint32_t area_pct = kNdTaaLite2AreaMin;
  bool area_clamped = false;
  bool frag_off = false;   // a direct scope drew nothing: the direct form off for the launch (the fallback runs)
  NdTaaFullGuard guard;    // the direct form's guard (a block = the fallback form)
  uint32_t guard_logged = kNdTaaFgRun;
  bool hang_off = false;   // a fallback sample (or a direct one while the guard is blocked) > the hang limit: mode 4
                           // OFF for the launch (NdTaaLite2HardNote; the taa-lite2 line's last field)
  bool off_logged = false;  // NdTaaLite2Blocks entered (logged once per block)
  uint32_t down_logged = kNdTaaL2DownNone;  // NdTaaLite2DownWhy logged (once per reason)
  uint8_t ts_kind[2] = {};  // the slot's sample: 0 none / fallback, 1 + kNdTaaFgSample* = a direct sample
  bool half_used = false;
  // the 5 s window (the taa-lite2 line)
  uint64_t frames = 0, direct = 0, fallback = 0, fb_apply = 0, fb_noapply = 0, fb_failed = 0, unstaged = 0;
  uint64_t clamped = 0, cover_resets = 0, direct_failed = 0;
  uint64_t gpu_ns = 0, gpu_n = 0, gpu_max_ns = 0, dgpu_ns = 0, dgpu_n = 0;
  std::array<uint64_t, kNdTaaL2DRCount> why{};
  // (Q3S LITE2-CX) the fallback form under the latched xr_hgate: frames drawn on a CXFULL witness / refused without
  // one (by cxfull_v1 reason), and the launch rule's line (logged once)
  uint64_t cx_fb_ok = 0, cx_fb_deny = 0;
  std::array<uint64_t, 16> cx_fb_why{};
  bool cx_logged = false;
  NdTaaLite2CxParkState cx_park;  // runs of frames without a witness: mode 4 parked as mode 3 (nd_taa_lite2_logic.h)
  uint64_t cx_parked_frames = 0;  // the 5 s window: frames mode 3 ran for a parked mode 4
};

// The pipelines, layout and sets (once per launch; any failure = no LITE2 for the launch: refused res, logged).
bool TaaLite2Init(TaaLite2Gpu& g) {
  if (g.tried) return g.ok;
  g.tried = true;
  const ui::vulkan::VulkanDevice* const vd = g.device;
  if (!vd || !::quest_nd::kNdTaaLite2SpvValid || !::quest_nd::kNdTaaDirectSpvValid) {
    NdLog("taa-lite2: refused: no SPIR-V (TAA LITE2 off for this launch)");
    return false;
  }
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto fail = [&](const char* why) {
    NdLog(fmt::format("taa-lite2: objects FAILED: {} (TAA LITE2 off for this launch: refused res)", why));
    return false;
  };
  g.vs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaDirectVsSpv, sizeof(::quest_nd::kNdTaaDirectVsSpv));
  g.fs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaLite2FsSpv, sizeof(::quest_nd::kNdTaaLite2FsSpv));
  if (!g.vs || !g.fs) return fail("shader modules");
  std::array<VkDescriptorSetLayoutBinding, 3> b{};
  for (uint32_t i = 0; i < 3; ++i) {  // 0 depth + nearest, 1 the scene (P / the target) + nearest, 2 history + linear
    b[i].binding = i;
    b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[i].descriptorCount = 1;
    b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set_info.bindingCount = 3;
  set_info.pBindings = b.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &g.set_layout) != VK_SUCCESS) {
    g.set_layout = VK_NULL_HANDLE;
    return fail("set layout");
  }
  const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, kNdTaaLite2PushBytes};
  VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &g.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &g.layout) != VK_SUCCESS) {
    g.layout = VK_NULL_HANDLE;
    return fail("pipeline layout");
  }
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * 3};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.pool) != VK_SUCCESS) {
    g.pool = VK_NULL_HANDLE;
    return fail("descriptor pool");
  }
  const VkDescriptorSetLayout layouts[4] = {g.set_layout, g.set_layout, g.set_layout, g.set_layout};
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = g.pool;
  allocate.descriptorSetCount = 4;
  allocate.pSetLayouts = layouts;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &g.sets[0][0]) != VK_SUCCESS) return fail("descriptor sets");
  // the graphics pipeline: the state (no vertex input, a full-screen triangle, no cull / depth / blend, dynamic
  // viewport + scissor), two RGBA8 colour attachments (0 history, 1 the eye / the apply image), every channel written
  for (uint32_t half = 0; half < 2; ++half) {
    const VkBool32 kh = half ? VK_TRUE : VK_FALSE;
    const VkSpecializationMapEntry entry{kNdTaaLiteHalfSpecId, 0, sizeof(kh)};
    const VkSpecializationInfo spec{1, &entry, sizeof(kh), &kh};
    VkPipelineShaderStageCreateInfo st[2]{};
    for (int i = 0; i < 2; ++i) {
      st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
      st[i].module = i ? g.fs : g.vs;
      st[i].pName = "main";
    }
    st[1].pSpecializationInfo = &spec;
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
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState cba[2]{};
    for (auto& a : cba) {
      a.blendEnable = VK_FALSE;
      a.colorWriteMask =
          VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    }
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 2;
    cbs.pAttachments = cba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = 2;
    ri.pColorAttachmentFormats = formats;
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.pNext = &ri;
    gi.stageCount = 2;
    gi.pStages = st;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vps;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &dss;
    gi.pColorBlendState = &cbs;
    gi.pDynamicState = &dy;
    gi.layout = g.layout;
    if (dfn.vkCreateGraphicsPipelines(device, g.cache, 1, &gi, nullptr, &g.pipe[half]) != VK_SUCCESS) {
      g.pipe[half] = VK_NULL_HANDLE;
      if (!half) return fail("graphics pipeline (fp32)");
      NdLog("taa-lite2: fp16 pipeline FAILED; LITE2 runs the fp32 pipeline");
    }
  }
  g.ok = true;
  NdLog(fmt::format("taa-lite2: objects ready (fragment pass on the FULL-direct skeleton: vs {} words, fs {} words, "
                    "fp16 pipeline {}, push {} B)",
                    sizeof(::quest_nd::kNdTaaDirectVsSpv) / 4, sizeof(::quest_nd::kNdTaaLite2FsSpv) / 4,
                    g.pipe[1] ? "ok" : "MISSING", kNdTaaLite2PushBytes));
  return true;
}

void TaaLite2DestroyResources(TaaLite2Gpu& g) {
  if (!g.device) return;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  for (uint32_t slot = 0; slot < 2; ++slot) {
    for (uint32_t e = 0; e < 2; ++e) {
      if (g.hist_view[slot][e]) dfn.vkDestroyImageView(device, g.hist_view[slot][e], nullptr);
      g.hist_view[slot][e] = VK_NULL_HANDLE;
    }
    if (g.hist[slot]) dfn.vkDestroyImage(device, g.hist[slot], nullptr);
    if (g.hist_mem[slot]) dfn.vkFreeMemory(device, g.hist_mem[slot], nullptr);
    g.hist[slot] = VK_NULL_HANDLE;
    g.hist_mem[slot] = VK_NULL_HANDLE;
  }
  if (g.apply_view) dfn.vkDestroyImageView(device, g.apply_view, nullptr);
  if (g.apply) dfn.vkDestroyImage(device, g.apply, nullptr);  // (its twin: the stereo layer's doomed list)
  if (g.apply_mem) dfn.vkFreeMemory(device, g.apply_mem, nullptr);
  g.apply_view = VK_NULL_HANDLE;
  g.apply = VK_NULL_HANDLE;
  g.apply_mem = VK_NULL_HANDLE;
  g.width = g.height = 0;
  g.cleared = false;
  g.written[0] = g.written[1] = NdTaaRect{};
}

// The history (2 slots x 2-layer RGBA8: COLOR_ATTACHMENT | SAMPLED | TRANSFER_DST - a 2-layer image is never an eye
// image) and the apply image (1 layer at the eye size through the wrapped vkCreateImage: an eye image with a twin).
bool TaaLite2EnsureResources(TaaLite2Gpu& g, uint32_t width, uint32_t height) {
  if (g.res_failed) return false;
  if (g.hist[0] && g.width == width && g.height == height) return true;
  if (g.hist[0]) TaaLite2DestroyResources(g);  // (a size change: frames are serial, the last reader has completed)
  const ui::vulkan::VulkanDevice* const vd = g.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto create = [&](uint32_t layers, VkImageUsageFlags usage, VkImage& image, VkDeviceMemory& memory) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal, image,
                                                          memory)) {
      image = VK_NULL_HANDLE;
      memory = VK_NULL_HANDLE;
      return false;
    }
    return true;
  };
  const auto view = [&](VkImage image, uint32_t layer, VkImageView& out) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1);
    if (dfn.vkCreateImageView(device, &info, nullptr, &out) != VK_SUCCESS) {
      out = VK_NULL_HANDLE;
      return false;
    }
    return true;
  };
  bool ok = true;
  for (uint32_t slot = 0; slot < 2 && ok; ++slot) {
    ok = create(2,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                g.hist[slot], g.hist_mem[slot]);
    for (uint32_t e = 0; e < 2 && ok; ++e) ok = view(g.hist[slot], e, g.hist_view[slot][e]);
  }
  ok = ok && create(1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, g.apply, g.apply_mem) &&
       view(g.apply, 0, g.apply_view);
  if (!ok) {
    TaaLite2DestroyResources(g);
    g.res_failed = true;
    NdLog(fmt::format("taa-lite2: resources {}x{} FAILED (TAA LITE2 off for this launch: refused res)", width, height));
    return false;
  }
  g.width = width;
  g.height = height;
  g.cleared = false;
  NdLog(fmt::format("taa-lite2: resources {}x{} ({} MB: 2 x 2-layer RGBA8 history + the RGBA8 apply eye image and its "
                    "twin)",
                    width, height, (uint64_t(width) * height * 4 * (2 * 2 + 2)) >> 20));
  return true;
}

void TaaLite2Release(TaaLite2Gpu& g) {
  if (!g.device) return;
  TaaLite2DestroyResources(g);
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  if (g.pool) dfn.vkDestroyDescriptorPool(device, g.pool, nullptr);  // (frees the sets)
  for (VkPipeline p : g.pipe)
    if (p) dfn.vkDestroyPipeline(device, p, nullptr);
  if (g.layout) dfn.vkDestroyPipelineLayout(device, g.layout, nullptr);
  if (g.set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.set_layout, nullptr);
  if (g.vs) dfn.vkDestroyShaderModule(device, g.vs, nullptr);
  if (g.fs) dfn.vkDestroyShaderModule(device, g.fs, nullptr);
  g = TaaLite2Gpu{};
}

// This frame's set of (slot, eye): the depth, the scene the pass reads (P on the direct form, the composite target on
// the fallback; texelFetch), the history slot read (its layer e, linear).
void TaaLite2WriteSet(const TaaLite2Gpu& g, VkDescriptorSet set, VkSampler nearest, VkSampler linear,
                      VkImageView depth, VkImageLayout depth_layout, VkImageView scene, VkImageLayout scene_layout,
                      VkImageView hist) {
  const VkDescriptorImageInfo images[3] = {{nearest, depth, depth_layout},
                                           {nearest, scene, scene_layout},
                                           {linear, hist, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  std::array<VkWriteDescriptorSet, 3> writes{};
  for (uint32_t i = 0; i < 3; ++i) {
    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[i].dstSet = set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[i].pImageInfo = &images[i];
  }
  g.device->functions().vkUpdateDescriptorSets(g.device->device(), 3, writes.data(), 0, nullptr);
}

// One eye's scope: location 0 = the history layer (hist_layout), location 1 = the eye / apply image (eye_layout); both
// DONT_CARE (the full-screen triangle under the scissor = the render area writes every texel of it). The scope refuses
// to draw when it took a post rate map or is an eye scope (it would be replayed) - false: nothing drawn, the caller
// recovers / refuses (must never happen: the decision refused post hints first).
bool TaaLite2Draw(const TaaLite2Gpu& g, VkCommandBuffer cb, VkPipeline pipe, VkDescriptorSet set, VkImageView hist_out,
                  VkImageLayout hist_layout, VkImageView eye_out, VkImageLayout eye_layout, const NdTaaRect& area,
                  uint32_t vp_w, uint32_t vp_h, const NdTaaLite2Push& push) {
  const auto& dfn = g.device->functions();
  VkRenderingAttachmentInfo col[2]{};
  const VkImageView views[2] = {hist_out, eye_out};
  for (uint32_t i = 0; i < 2; ++i) {
    col[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    col[i].imageView = views[i];
    col[i].imageLayout = i ? eye_layout : hist_layout;
    col[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    col[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  }
  const VkRect2D rect{{area.x0, area.y0}, {uint32_t(area.x1 - area.x0), uint32_t(area.y1 - area.y0)}};
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = rect;
  info.layerCount = 1;
  info.colorAttachmentCount = 2;
  info.pColorAttachments = col;
  dfn.vkCmdBeginRendering(cb, &info);
  bool ok = true;
#if REX_PLATFORM_ANDROID
  float inner = 0.0f;
  uint32_t texel = 0;
  ok = quest_stereo::NdVrsPostScope(cb, &inner, &texel) <= 0 && quest_stereo::NdHostScopeNoTaint(cb);
#endif
  if (ok) {
    dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    dfn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
    dfn.vkCmdPushConstants(cb, g.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(NdTaaLite2Push), &push);
    const VkViewport vp{0.0f, 0.0f, float(vp_w), float(vp_h), 0.0f, 1.0f};
    dfn.vkCmdSetViewport(cb, 0, 1, &vp);
    dfn.vkCmdSetScissor(cb, 0, 1, &rect);
    dfn.vkCmdDraw(cb, 3, 1, 0, 0);
  }
  dfn.vkCmdEndRendering(cb);
  return ok;
}

// The 5 s line (only while mode 4 ran or a counter moved), then the window reset.
// src: the override sources (the leftover-prop hazard): "src=prop|cvar k=.. props[...]", the caller's
void TaaLite2Report(TaaLite2Gpu& g, uint64_t now_ns, bool mode4, const std::string& src) {
  if (mode4 || g.frames || g.direct || g.fallback || g.cx_park.parked || g.cx_parked_frames) {
    std::string why;
    for (uint32_t k = 1; k < kNdTaaL2DRCount; ++k)
      if (g.why[k]) why += fmt::format("{}{}:{}", why.empty() ? "" : ",", kNdTaaL2DRNames[k], g.why[k]);
    std::string cx;  // (Q3S LITE2-CX: only under the latched xr_hgate + CXFULL; absent otherwise, the line as before)
    if (g.cx_logged || g.cx_fb_ok || g.cx_fb_deny) {
      std::string cw;
      for (uint32_t k = 0; k < g.cx_fb_why.size(); ++k)
        if (g.cx_fb_why[k]) cw += fmt::format("{}r{}:{}", cw.empty() ? "" : ",", k, g.cx_fb_why[k]);
      cx = fmt::format(" cx[fb_ok={} fb_deny={} why={} park={} parked_frames={} parks={} unparks={}]", g.cx_fb_ok,
                       g.cx_fb_deny, cw.empty() ? "-" : cw, g.cx_park.parked ? 1 : 0, g.cx_parked_frames,
                       g.cx_park.parks, g.cx_park.unparks);
    }
    NdLog(fmt::format("taa-lite2: frames={} direct={} fallback={} fb_apply={} fb_noapply={} fb_failed={} unstaged={} "
                      "direct_failed={} area={}% clamped={} cover_resets={} fp16={} gpu_us={:.0f}/{} max={:.0f} "
                      "direct_us={:.0f}/{} why[{}] guard[st={} kind={} left={:.1f}s trips={}/{} hangs={} rearms={}] "
                      "frag_off={} objects={} res={}x{} {} hang_off={}{}",
                      g.frames, g.direct, g.fallback, g.fb_apply, g.fb_noapply, g.fb_failed, g.unstaged,
                      g.direct_failed, g.area_pct, g.clamped, g.cover_resets, g.half_used ? 1 : 0,
                      g.gpu_n ? double(g.gpu_ns) / double(g.gpu_n) / 1000.0 : 0.0, g.gpu_n,
                      double(g.gpu_max_ns) / 1000.0, g.dgpu_n ? double(g.dgpu_ns) / double(g.dgpu_n) / 1000.0 : 0.0,
                      g.dgpu_n, why, kNdTaaFgNames[g.guard.state], kNdTaaTripNames[g.guard.kind],
                      g.guard.LeftS(now_ns), g.guard.trips_hard, g.guard.trips_slow, g.guard.hangs, g.guard.rearms,
                      g.frag_off ? 1 : 0, g.ok ? "ok" : (g.tried ? "FAILED" : "none"), g.width, g.height, src,
                      g.hang_off ? 1 : 0, cx));  // (hang_off before the 3S cx tail: smoke_tl2_judge.py's L2 regex reads the fields before)
  }
  g.cx_fb_ok = g.cx_fb_deny = g.cx_parked_frames = 0;
  g.cx_fb_why = {};
  g.frames = g.direct = g.fallback = g.fb_apply = g.fb_noapply = g.fb_failed = g.unstaged = 0;
  g.clamped = g.cover_resets = g.direct_failed = 0;
  g.gpu_ns = g.gpu_n = g.gpu_max_ns = g.dgpu_ns = g.dgpu_n = 0;
  g.why = {};
  g.guard.exempt = g.guard.counted = g.guard.ignored = 0;
}
}  // namespace
