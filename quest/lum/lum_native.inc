// Lum native (gta4_quest_lum_native, title side): the renderer side.
// Pure logic and the kernels' CPU model: quest/title/nd_lum_native.h; shaders quest/lum/shaders/lum_fs.vert, lum_a.frag,
// lum_b.frag -> lum_shaders_spv.h (quest/tools/lum/build_lum_shaders.sh). Included by graphics_system.cpp after the
// carblob pass.
//
// The carrier: T2's ResolveCommand (destination postfx+12's texture = 849) with quest_lum_tag / quest_lum_texture (the
// D3D texture of postfx+48 = the 5x5 level). The recorder's kResolve case calls LumNativeAfterT2 right after T2 was
// recorded (outside any scope; nothing else on this path when the tag is 0: one load and compare per resolve):
//   * op 3 (ceiling): counted, nothing drawn (the 5x5 level keeps its content);
//   * op 1 / 2: the O-LUM copy first when the tag says the 5x5 level holds the old chain of the last shadow frame and
//     the scratch S holds that frame's native 5x5 (both copied to this slot's readback words, compared when the slot
//     completes), then a timestamp, scope A (849 -> L1, our persistent R32F image of 849 / 8; an eye scope: the stereo
//     tape clamps it to the eye window and replays it into L1's twin once L1 is read-tainted, like 853 / 855), scope B
//     (L1 -> the 5x5 texture on op 1 / the scratch S on op 2; below 32 px: never windowed), a timestamp. On op 1 the 5x5
//     texture is then committed as a resolve of this frame (its layout SHADER_READ_ONLY, its content stamps as T2's).
// Readiness (quest_lum_native::SharedFeedback().ready): scope A was begun with a whole-eye treatment in both eyes (or stereo
// off) since L1 was created - before that the periphery of L1 (or of its twin) is undefined, so the title sends only
// shadow frames. Blocked for the session: the GPU time of the pass pair over kTripMs, or a resource failure. A refusal
// on an op-1 frame bumps SharedFeedback().refused (the title cools down 64 eligible frames with shadow frames).
// Validation (quest_lum_native::Validation, SharedFeedback().validated): ready is not proof. Each op 1 / 2 frame names
// its generation (L1 size, 849 / 5x5 native images, scope A's stereo kind) after scope A; a valid O-LUM PASS of a
// scratch of that generation validates it, a valid FAIL or a generation change revokes it. An op-1 frame of an
// unvalidated generation is refused (scratch only, kRUnvalidated) - the title replaces only while validated. Line
// "lum-native-render ..." (GTA4ND) every 300 tagged frames.

struct Gta4NativeGraphicsSystem::LumNativeState {
  static constexpr uint32_t kSlots = NativeFrameContextRing::kSlotCount;
  struct Img {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t w = 0, h = 0;
  };
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool init_tried = false, init_ok = false;
  VkShaderModule vs = VK_NULL_HANDLE, fa = VK_NULL_HANDLE, fb = VK_NULL_HANDLE;
  VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
  VkPipelineLayout pl = VK_NULL_HANDLE;
  VkPipeline pa = VK_NULL_HANDLE, pb = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  std::array<std::array<VkDescriptorSet, 2>, kSlots> sets{};
  std::array<std::array<VkImageView, 2>, kSlots> set_views{};
  Img l1, s5;
  std::vector<Img> retired;  // (an L1 of an older size: destroyed at release, frames in flight may read it)
  bool l1_full = false;       // scope A ran with a whole-eye treatment since L1 was created
  bool s5_written = false;
  NativeUploadBuffer rb;      // per slot 64 floats: S (25) and the 5x5 level (25)
  bool rb_coherent = false;
  std::array<uint8_t, kSlots> rb_pending{};
  VkQueryPool qp = VK_NULL_HANDLE;
  double tick_ns = 0.0;
  uint64_t mask = 0;
  std::array<uint8_t, kSlots> ts_ready{};
  // the window
  uint64_t frames = 0, replace = 0, shadow = 0, ceiling = 0, whole = 0, windowed = 0, s5_dead = 0;
  uint64_t refused[quest_lum_native::kRWhys] = {};
  uint64_t cmp_n = 0, cmp_pass = 0, cmp_fail = 0, cmp_invalid = 0;
  double cmp_max_cur = 0.0, cmp_max_texel = 0.0, cmp_sum_cur = 0.0;
  uint64_t ms_n = 0;
  double ms_sum = 0.0, ms_max = 0.0;
  bool tripped = false;
  // the generation's validation (quest_lum_native::Validation; SharedFeedback().validated mirrors val.Validated()).
  // s5_gen / s5_dst: the generation and the 5x5 texture's native image the scratch was written under; rb_gen: the
  // generation of the scratch copied into a slot's readback words. a_kind: scope A's stereo treatment kind this frame.
  // cmp_stale: compares dropped because the scratch's generation / destination changed.
  quest_lum_native::Validation val;
  uint64_t s5_gen = 0, s5_dst = 0;
  std::array<uint64_t, kSlots> rb_gen{};
  uint32_t a_kind = 0;
  uint64_t cmp_stale = 0;
  // seq = this LumNativeAfterT2 call's number (every call); s5_seq = the call that wrote the scratch
  // (quest_lum_native::PlanCompare pairs a scratch only with the immediately next call)
  uint64_t seq = 0, s5_seq = 0;
};

namespace {
constexpr uint32_t kLumRbStride = 64 * sizeof(float);
void LumNativeLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
#else
  REXLOG_INFO("{}", line);
#endif
}
}  // namespace

void Gta4NativeGraphicsSystem::LumNativeAfterT2(VkCommandBuffer command_buffer, const NativeCommand& command,
                                                const ResolveCommand& resolve, bool recorded,
                                                uint32_t submitted_frame) {
  namespace ln = quest_lum_native;
  if (!lum_native_) lum_native_ = std::make_shared<LumNativeState>();
  LumNativeState& s = *lum_native_;
  const uint32_t op = ln::TagOp(resolve.quest_lum_tag);
  ++s.frames;
  ++s.seq;
  const auto line = [&]() {
    if (s.frames < 300) return;
    std::string r;
    for (uint32_t i = 0; i < ln::kRWhys; ++i) r += fmt::format("{}{}:{}", i ? "," : "", ln::kRWhyNames[i], s.refused[i]);
    LumNativeLog(fmt::format(
        "lum-native-render frames={} replace={} shadow={} ceiling={} refused[{}] ready={} blocked={} l1={}x{} "
        "whole={} windowed={} s5_dead={} o_lum[n={} pass={} fail={} invalid={} max_rel_cur={:.3g} mean_rel_cur={:.3g} "
        "max_rel_texel={:.3g} max_codes={:.3f} tol_cur={:.3g} tol_texel={:.3g}] gpu_ms_avg={:.4f} gpu_ms_max={:.4f} "
        "n_ms={} trip={} valid[gen={} validated={} validations={} revocations={} fails={} stale={} latched={} "
        "failed_gens={} latched_passes={} exhausted={}]",
        s.frames, s.replace, s.shadow, s.ceiling, r, ln::SharedFeedback().ready.load(std::memory_order_relaxed),
        ln::SharedFeedback().blocked.load(std::memory_order_relaxed), s.l1.w, s.l1.h, s.whole, s.windowed, s.s5_dead, s.cmp_n,
        s.cmp_pass, s.cmp_fail, s.cmp_invalid, s.cmp_max_cur, s.cmp_n ? s.cmp_sum_cur / double(s.cmp_n) : 0.0,
        s.cmp_max_texel, 255.0 * s.cmp_max_cur, ln::kTolCur, ln::kTolTexel,
        s.ms_n ? s.ms_sum / double(s.ms_n) : 0.0, s.ms_max, s.ms_n, s.tripped ? 1 : 0, s.val.Gen(),
        s.val.Validated() ? 1 : 0, s.val.Validations(), s.val.Revocations(), s.val.Fails(), s.cmp_stale,
        s.val.Latched() ? 1 : 0, s.val.FailedGens(), s.val.LatchedPasses(), s.val.Exhausted() ? 1 : 0));
    s.frames = s.replace = s.shadow = s.ceiling = s.whole = s.windowed = s.s5_dead = 0;
    for (uint64_t& x : s.refused) x = 0;
    s.cmp_n = s.cmp_pass = s.cmp_fail = s.cmp_invalid = s.cmp_stale = 0;
    s.cmp_max_cur = s.cmp_max_texel = s.cmp_sum_cur = 0.0;
    s.ms_n = 0;
    s.ms_sum = s.ms_max = 0.0;
  };
  const auto refuse = [&](ln::RWhy why) {
    ++s.refused[why];
    // a refused call writes no new scratch, and the old chain may run after it - the pending scratch has no pair any
    // more (PlanCompare's seq rule says the same; this keeps the flag honest)
    s.s5_written = false;
    if (op == ln::kOpReplace) ln::SharedFeedback().refused.fetch_add(1, std::memory_order_relaxed);
    line();
  };
  if (op == ln::kOpNone) return refuse(ln::kRTag);
  if (op == ln::kOpCeiling) {
    ++s.ceiling;
    return line();
  }
  if (s.tripped || ln::SharedFeedback().blocked.load(std::memory_order_relaxed)) return refuse(ln::kRBlocked);
  if (!recorded) return refuse(ln::kRT2);
  const uint32_t slot = active_frame_slot_;
  if (slot >= LumNativeState::kSlots || !command.resolve_destination) return refuse(ln::kRT2);

  const auto perm = [&](ln::RWhy why, const char* what) {
    ln::SharedFeedback().blocked.store(1, std::memory_order_relaxed);
    LumNativeLog(fmt::format("lum-native-render: blocked for the session: {}", what));
    return refuse(why);
  };
  // 849: T2's destination
  auto src_it = native_texture_images_.find(command.resolve_destination->generation);
  NativeTextureImage* src = src_it != native_texture_images_.end() ? src_it->second.get() : nullptr;
  if (!src || src->aspect != VK_IMAGE_ASPECT_COLOR_BIT || src->samples != VK_SAMPLE_COUNT_1_BIT ||
      src->format != VK_FORMAT_R16G16B16A16_SFLOAT || !src->resource.image || !src->resource.view ||
      src->layout == VK_IMAGE_LAYOUT_UNDEFINED || src->view_type != VK_IMAGE_VIEW_TYPE_2D ||
      (src->logical_width && src->logical_width != src->width) ||
      (src->logical_height && src->logical_height != src->height))
    return src && src->format != VK_FORMAT_R16G16B16A16_SFLOAT ? perm(ln::kRSrc, "849 not RGBA16F") : refuse(ln::kRSrc);
  uint32_t w1 = 0, h1 = 0;
  if (!ln::L1Size(src->width, src->height, &w1, &h1)) return refuse(ln::kRSize);

  // the 5x5 texture (postfx+48's D3D texture): its current generation
  NativeTextureImage* dst = nullptr;
  uint64_t dst_generation = 0;  // (part of the validated generation)
  {
    uint64_t generation = 0;
    {
      std::lock_guard lock(texture_resource_mutex_);
      const auto it = texture_resources_.find(resolve.quest_lum_texture);
      if (it != texture_resources_.end() && it->second) generation = it->second->generation;
    }
    if (generation) {
      const auto dit = native_texture_images_.find(generation);
      if (dit != native_texture_images_.end()) dst = dit->second.get();
    }
    dst_generation = dst ? generation : 0;
  }
  if (!dst || dst == src || dst->aspect != VK_IMAGE_ASPECT_COLOR_BIT || dst->samples != VK_SAMPLE_COUNT_1_BIT ||
      dst->format != VK_FORMAT_R32_SFLOAT || dst->width != ln::kOut || dst->height != ln::kOut ||
      !dst->resource.image || (op == ln::kOpReplace && !(dst->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) ||
      dst->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
    // a permanent mismatch (format / size / usage) would refuse every replace frame forever (64-frame cooldown loop,
    // one stale 5x5 frame per loop): blocked for the session instead
    if (dst && dst != src &&
        (dst->format != VK_FORMAT_R32_SFLOAT || dst->width != ln::kOut || dst->height != ln::kOut ||
         (op == ln::kOpReplace && !(dst->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))))
      return perm(ln::kRDst, "5x5 texture not R32F 5x5 colour attachment");
    return refuse(ln::kRDst);
  }
  const VkImageView dst_view = op == ln::kOpReplace ? GetOrCreateTextureMipView(*dst, 0) : VK_NULL_HANDLE;
  if (op == ln::kOpReplace && !dst_view) return refuse(ln::kRDst);

  // ---- resources (synchronous on the recorder thread: the first tagged frame hitches once) -----------------------
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vp ? vp->vulkan_device() : nullptr;
  if (!vd) return refuse(ln::kRRes);
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto block = [&](const char* why) {
    ln::SharedFeedback().blocked.store(1, std::memory_order_relaxed);
    LumNativeLog(fmt::format("lum-native-render: blocked for the session: {}", why));
    return refuse(ln::kRRes);
  };
  if (!s.init_tried) {
    s.init_tried = true;
    s.device = vd;
    const auto& ifn = vd->vulkan_instance()->functions();
    VkFormatProperties fp{};
    ifn.vkGetPhysicalDeviceFormatProperties(vd->physical_device(), VK_FORMAT_R32_SFLOAT, &fp);
    constexpr VkFormatFeatureFlags kNeed32 = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                             VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if ((fp.optimalTilingFeatures & kNeed32) != kNeed32) return block("R32F attachment / linear filter / transfer src");
    VkPhysicalDeviceProperties props{};
    ifn.vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
    uint32_t families = 0;
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, nullptr);
    std::vector<VkQueueFamilyProperties> family(families);
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, family.data());
    const uint32_t f = vd->queue_family_native_offscreen();
    const uint32_t bits = f < families ? family[f].timestampValidBits : 0;
    if (!bits || props.limits.timestampPeriod <= 0.0f) return block("no timestamps (the trip needs them)");
    s.tick_ns = props.limits.timestampPeriod;
    s.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 2 * LumNativeState::kSlots;
    if (dfn.vkCreateQueryPool(device, &qi, nullptr, &s.qp) != VK_SUCCESS) {
      s.qp = VK_NULL_HANDLE;
      return block("query pool");
    }
    if (!::quest_nd::kLumShadersSpvValid) return block("shader header");
    s.vs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kLumVsSpv, sizeof(::quest_nd::kLumVsSpv));
    s.fa = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kLumASpv, sizeof(::quest_nd::kLumASpv));
    s.fb = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kLumBSpv, sizeof(::quest_nd::kLumBSpv));
    if (!s.vs || !s.fa || !s.fb) return block("shader modules");
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    if (dfn.vkCreateSampler(device, &si, nullptr, &s.sampler) != VK_SUCCESS) {
      s.sampler = VK_NULL_HANDLE;
      return block("sampler");
    }
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 1;
    li.pBindings = &b;
    if (dfn.vkCreateDescriptorSetLayout(device, &li, nullptr, &s.dsl) != VK_SUCCESS) {
      s.dsl = VK_NULL_HANDLE;
      return block("set layout");
    }
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &s.dsl;
    if (dfn.vkCreatePipelineLayout(device, &pli, nullptr, &s.pl) != VK_SUCCESS) {
      s.pl = VK_NULL_HANDLE;
      return block("pipeline layout");
    }
    for (int which = 0; which < 2; ++which) {
      VkPipelineShaderStageCreateInfo st[2]{};
      for (int i = 0; i < 2; ++i) {
        st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        st[i].module = i ? (which ? s.fb : s.fa) : s.vs;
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
      VkPipelineColorBlendAttachmentState cba{};
      cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
      VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
      cbs.attachmentCount = 1;
      cbs.pAttachments = &cba;
      const std::array<VkDynamicState, 2> dyn = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
      VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
      dy.dynamicStateCount = uint32_t(dyn.size());
      dy.pDynamicStates = dyn.data();
      const VkFormat color = VK_FORMAT_R32_SFLOAT;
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
      gi.layout = s.pl;
      VkPipeline& out = which ? s.pb : s.pa;
      if (dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &gi, nullptr, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
        return block("pipelines");
      }
    }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * LumNativeState::kSlots};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 2 * LumNativeState::kSlots;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (dfn.vkCreateDescriptorPool(device, &pi, nullptr, &s.pool) != VK_SUCCESS) {
      s.pool = VK_NULL_HANDLE;
      return block("descriptor pool");
    }
    std::array<VkDescriptorSetLayout, 2 * LumNativeState::kSlots> layouts;
    layouts.fill(s.dsl);
    std::array<VkDescriptorSet, 2 * LumNativeState::kSlots> all{};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = s.pool;
    ai.descriptorSetCount = uint32_t(layouts.size());
    ai.pSetLayouts = layouts.data();
    if (dfn.vkAllocateDescriptorSets(device, &ai, all.data()) != VK_SUCCESS) return block("descriptor sets");
    for (uint32_t i = 0; i < LumNativeState::kSlots; ++i) s.sets[i] = {all[2 * i], all[2 * i + 1]};
    if (!CreateNativeUploadBuffer(VkDeviceSize(kLumRbStride) * LumNativeState::kSlots, s.rb, true) || !s.rb.mapping) {
      s.rb = NativeUploadBuffer{};
      return block("readback buffer");
    }
    s.rb_coherent = (vd->memory_types().host_coherent & (1u << s.rb.memory_type)) != 0;
    s.init_ok = true;
    LumNativeLog(fmt::format("lum-native-render: resources ok (vs {} words, A {} words, B {} words, ts bits {})",
                             sizeof(::quest_nd::kLumVsSpv) / 4, sizeof(::quest_nd::kLumASpv) / 4,
                             sizeof(::quest_nd::kLumBSpv) / 4, bits));
  }
  if (!s.init_ok) return refuse(ln::kRRes);
  const auto make_img = [&](LumNativeState::Img& img, uint32_t w, uint32_t h) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R32_SFLOAT;
    info.extent = {w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    img = LumNativeState::Img{};
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                          img.image, img.memory))
      return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R32_SFLOAT;
    vi.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    if (dfn.vkCreateImageView(device, &vi, nullptr, &img.view) != VK_SUCCESS) {
      img.view = VK_NULL_HANDLE;
      return false;
    }
    img.w = w;
    img.h = h;
    return true;
  };
  if (s.l1.w != w1 || s.l1.h != h1) {
    if (s.l1.image) s.retired.push_back(s.l1);
    s.l1 = {};
    s.l1_full = false;
    ln::SharedFeedback().ready.store(0, std::memory_order_relaxed);
    ln::SharedFeedback().validated.store(0, std::memory_order_relaxed);  // (the key's L1 size changes too)
    if (!make_img(s.l1, w1, h1)) {
      s.retired.push_back(s.l1);
      s.l1 = {};
      return block("L1 image");
    }
  }
  if (!s.s5.image && !make_img(s.s5, ln::kOut, ln::kOut)) {
    s.retired.push_back(s.s5);
    s.s5 = {};
    return block("scratch image");
  }

  const auto barrier = [&](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                           VkPipelineStageFlags src_stages, VkAccessFlags dst_access, VkPipelineStageFlags dst_stages) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    dfn.vkCmdPipelineBarrier(command_buffer, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1, &b);
  };
  const auto to_layout = [&](NativeTextureImage& t, VkImageLayout to, VkAccessFlags dst_access,
                             VkPipelineStageFlags dst_stages) {
    const NativeImageLayoutSynchronization from = ColorImageLayoutSynchronization(t.layout);
    barrier(t.resource.image, t.layout, to, from.access, from.stages, dst_access, dst_stages);
    t.layout = to;
  };
  const auto own_to = [&](LumNativeState::Img& img, VkImageLayout to, VkAccessFlags dst_access,
                          VkPipelineStageFlags dst_stages) {
    const NativeImageLayoutSynchronization from = ColorImageLayoutSynchronization(img.layout);
    barrier(img.image, img.layout, to, from.access, from.stages, dst_access, dst_stages);
    img.layout = to;
  };

  // ---- O-LUM: the scratch of the last shadow frame against the 5x5 level (the old chain of that frame) -------------
  // (quest_lum_native::PlanCompare: no copy source -> counted invalid; the 5x5 texture is not the image the old chain
  // wrote on the scratch's frame -> stale; the scratch is not the previous call's -> stale (scratch(N) against
  // chain(N+1) is no pair). Stale: dropped, the scratch is spent.)
  ln::CmpIn cin;
  cin.tag_compare = ln::TagCompare(resolve.quest_lum_tag);
  cin.s5_written = s.s5_written;
  cin.copy_src = (dst->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
  cin.rb_busy = s.rb_pending[slot] != 0;
  cin.s5_dst = s.s5_dst;
  cin.dst = dst_generation;
  cin.s5_seq = s.s5_seq;
  cin.seq = s.seq;
  const ln::CmpPlan cmp = ln::PlanCompare(cin);
  if (cmp.invalid_no_src) ++s.cmp_invalid;  // (the 5x5 texture cannot be a copy source: no O-LUM on this device build)
  if (cmp.act == ln::kCmpStale) {
    ++s.cmp_stale;
    s.s5_written = false;
  }
  if (cmp.act == ln::kCmpCopy) {
    own_to(s.s5, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkImageLayout dst_was = dst->layout;
    to_layout(*dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {ln::kOut, ln::kOut, 1};
    c.bufferOffset = VkDeviceSize(slot) * kLumRbStride;
    dfn.vkCmdCopyImageToBuffer(command_buffer, s.s5.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.rb.buffer, 1, &c);
    c.bufferOffset += 32 * sizeof(float);
    dfn.vkCmdCopyImageToBuffer(command_buffer, dst->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.rb.buffer, 1,
                               &c);
    VkBufferMemoryBarrier bb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    bb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    bb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    bb.srcQueueFamilyIndex = bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bb.buffer = s.rb.buffer;
    bb.offset = VkDeviceSize(slot) * kLumRbStride;
    bb.size = kLumRbStride;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                             &bb, 0, nullptr);
    to_layout(*dst, dst_was == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : dst_was,
              VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    s.rb_pending[slot] = 1;
    s.rb_gen[slot] = s.s5_gen;  // (the compare validates / revokes only this generation)
    s.s5_written = false;  // (one compare per scratch)
  }

  // ---- the passes --------------------------------------------------------------------------------------------------
  dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2);
  // the sets of this slot (rewritten only when a view changed: the slot has no work in flight now)
  const std::array<VkImageView, 2> views = {src->resource.view, s.l1.view};
  for (uint32_t i = 0; i < 2; ++i) {
    if (s.set_views[slot][i] == views[i]) continue;
    VkDescriptorImageInfo ii{s.sampler, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = s.sets[slot][i];
    w.dstBinding = 0;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    dfn.vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
    s.set_views[slot][i] = views[i];
  }
  if (src->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    to_layout(*src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
  const bool l1_first = s.l1.layout == VK_IMAGE_LAYOUT_UNDEFINED;
  own_to(s.l1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
  const auto scope = [&](VkImageView view, uint32_t w, uint32_t h, VkAttachmentLoadOp load, VkPipeline pipe,
                         VkDescriptorSet set, int check) {  // check: 0 none, 1 L1 readiness + dead skip, 2 dead skip
    VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    a.imageView = view;
    a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    a.loadOp = load;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea = {{0, 0}, {w, h}};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &a;
    const auto draw = [&]() {
      dfn.vkCmdBeginRendering(command_buffer, &info);
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pl, 0, 1, &set, 0, nullptr);
      const VkViewport v{0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f};
      dfn.vkCmdSetViewport(command_buffer, 0, 1, &v);
      const VkRect2D sc{{0, 0}, {w, h}};
      dfn.vkCmdSetScissor(command_buffer, 0, 1, &sc);
      dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
      dfn.vkCmdEndRendering(command_buffer);
      return true;
    };
#if REX_PLATFORM_ANDROID
    if (check) {
      // the stereo layer's treatment of this scope now: the dead skip refuses; a whole eye in both eyes (or not an eye
      // scope: stereo off / not yet read-tainted, the image written whole) is the readiness step
      const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
      if (t.dead_skip) return false;
      if (check != 1) return draw();
      s.a_kind = t.kind;  // (scope A's stereo treatment, part of the generation)
      const auto full = [&](const VkRect2D& r) {
        return r.offset.x == 0 && r.offset.y == 0 && r.extent.width == w && r.extent.height == h;
      };
      const bool whole = t.kind != 1 || (full(t.left_area) && full(t.right_area));
      // (kind 0 = not recorded: the left image is written whole, the right twin not at all - readiness needs kind 1)
      if (t.kind == 1 && whole) s.l1_full = true;
      ++(whole ? s.whole : s.windowed);
    }
#else
    if (check == 1) {
      s.l1_full = true;
      ++s.whole;
      s.a_kind = 0;
    }
#endif
    return draw();
  };
  // Dead skip: L1's only consumer is scope B (and the scratch's is the O-LUM copy), which the stereo layer cannot see
  // before it runs; declared here so an image idle after a gap of >= kIdle frames without a tagged frame (mode
  // switch, loading screen, pause, bloom off) is consumed in this frame and its scope runs (else scope A would be
  // refused 'dead' forever: scope B never draws, so L1 is never consumed again). Same as present_flash.inc.
  quest_stereo::FrameRead(s.l1.image, true);
  // scope A: LOAD keeps L1's periphery (the stale part outside the eye window, as the guest's 855 level); the first
  // frame of an L1 clears it (the title sends only shadow frames until a whole-eye frame wrote it in both eyes)
  if (!scope(s.l1.view, w1, h1, l1_first ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD, s.pa,
             s.sets[slot][0], 1)) {
    own_to(s.l1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
    s.ts_ready[slot] = 1;
    return refuse(ln::kRDead);
  }
  if (s.l1_full) ln::SharedFeedback().ready.store(1, std::memory_order_relaxed);
  // this frame's resource generation; a change revokes the validation (ready stays: L1 is filled, but its result
  // is not proven for the new inputs)
  s.val.Observe(ln::MakeGenKey(w1, h1, command.resolve_destination->generation, dst_generation, s.a_kind));
  ln::SharedFeedback().validated.store(s.val.Validated() ? 1u : 0u, std::memory_order_relaxed);
  own_to(s.l1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
  // quest_lum_native::PlanFrame (the decisions are host-tested there). not_full: a replace frame sent before the
  // renderer reset readiness (L1 re-created on a size change, the title a frame or two ahead): L1's periphery is
  // still the clear value, so the 5x5 is not written (it keeps its last value) - scratch only. unvalidated: a replace
  // frame of a generation not validated (the title decided before it saw a revocation / a generation change): the
  // same - scratch only, not compared, the 5x5 keeps its last value.
  const ln::RPlan plan = ln::PlanFrame(op, s.l1_full, s.val.Validated());
  const bool not_full = plan.not_full;
  const bool unvalidated = plan.unvalidated;
  // scope B: the whole 5x5 is written (DONT_CARE)
  if (plan.write_dst) {
    to_layout(*dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    scope(dst_view, ln::kOut, ln::kOut, VK_ATTACHMENT_LOAD_OP_DONT_CARE, s.pb, s.sets[slot][1], 0);
    to_layout(*dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    // written this frame: the stamps of a resolve of 849's content (what row k samples is current)
    dst->content.CommitResolve(submitted_frame, src->content.last_source_write_serial);
    dst->aspect_content.CopyFrom(src->aspect_content, VK_IMAGE_ASPECT_COLOR_BIT, next_surface_write_serial_++);
    ++s.replace;
  } else {
    own_to(s.s5, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    quest_stereo::FrameRead(s.s5.image, true);  // (its consumer, the next O-LUM copy, comes later: see L1 above)
    const bool s5_drawn =
        scope(s.s5.view, ln::kOut, ln::kOut, VK_ATTACHMENT_LOAD_OP_DONT_CARE, s.pb, s.sets[slot][1], 2);
    own_to(s.s5, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    if (!s5_drawn) {
      ++s.s5_dead;  // (dead-skipped despite the declaration: nothing written, nothing to compare)
    } else if (plan.scratch_compare) {  // (a refused replace's scratch is not compared: the 5x5 was not rewritten by
                                        // the chain either)
      s.s5_written = true;
      s.s5_gen = s.val.Gen();
      s.s5_dst = dst_generation;
      s.s5_seq = s.seq;
      ++s.shadow;
    }
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
  s.ts_ready[slot] = 1;
  // the next title draw binds everything again (our pipeline / set replaced the bound ones)
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  if (not_full) return refuse(ln::kRNotFull);
  if (unvalidated) return refuse(ln::kRUnvalidated);
  line();
}

void Gta4NativeGraphicsSystem::LumNativeOnSlotCompleted(uint32_t slot) {
  if (!lum_native_) [[likely]] return;
  namespace ln = quest_lum_native;
  LumNativeState& s = *lum_native_;
  if (slot >= LumNativeState::kSlots || !s.device) return;
  const auto& dfn = s.device->functions();
  if (s.rb_pending[slot] && s.rb.mapping) {
    s.rb_pending[slot] = 0;
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.rb.memory;
    range.size = VK_WHOLE_SIZE;
    if (!s.rb_coherent) dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    float words[64];
    std::memcpy(words, s.rb.mapping + size_t(slot) * kLumRbStride, sizeof(words));
    const ln::Compare c = ln::CompareLevels(words, words + 32);
    if (!c.valid) {
      ++s.cmp_invalid;
    } else {
      ++s.cmp_n;
      ++(c.pass ? s.cmp_pass : s.cmp_fail);
      s.cmp_max_cur = std::max(s.cmp_max_cur, c.rel_cur);
      s.cmp_max_texel = std::max(s.cmp_max_texel, c.rel_texel);
      s.cmp_sum_cur += c.rel_cur;
    }
    // the result decides the replacement of ITS generation (a valid FAIL revokes, a valid PASS validates; invalid /
    // stale: no change)
    const bool was = s.val.Validated();
    const ln::VNote note = s.val.Note(s.rb_gen[slot], c.valid, c.pass);
    if (note == ln::kVStale) ++s.cmp_stale;
    ln::SharedFeedback().validated.store(s.val.Validated() ? 1u : 0u, std::memory_order_relaxed);
    if (was != s.val.Validated())
      LumNativeLog(fmt::format("lum-native-render: generation {} {} (O-LUM {} rel_cur {:.3g} rel_texel {:.3g})",
                               s.val.Gen(), s.val.Validated() ? "VALIDATED" : "REVOKED: replacement stops",
                               ln::kVNoteNames[note], c.rel_cur, c.rel_texel));
  }
  if (!s.ts_ready[slot] || !s.qp) return;
  s.ts_ready[slot] = 0;
  uint64_t ts[2] = {};
  if (dfn.vkGetQueryPoolResults(s.device->device(), s.qp, slot * 2, 2, sizeof(ts), ts, sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
    return;
  const double ms = double((ts[1] - ts[0]) & s.mask) * s.tick_ns * 1e-6;
  ++s.ms_n;
  s.ms_sum += ms;
  s.ms_max = std::max(s.ms_max, ms);
  if (ms > ln::kTripMs && !s.tripped) {  // GPU-hang safety: blocked for the session
    s.tripped = true;
    ln::SharedFeedback().blocked.store(1, std::memory_order_relaxed);
    LumNativeLog(fmt::format("lum-native-render: TRIP {:.3f} ms > {:.1f} ms: blocked for the session", ms, ln::kTripMs));
  }
}

// Teardown (the device idle).
void Gta4NativeGraphicsSystem::LumNativeRelease() {
  if (!lum_native_) return;
  LumNativeState& s = *lum_native_;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    const auto destroy = [&](LumNativeState::Img& img) {
      if (img.view) dfn.vkDestroyImageView(device, img.view, nullptr);
      if (img.image) dfn.vkDestroyImage(device, img.image, nullptr);
      if (img.memory) dfn.vkFreeMemory(device, img.memory, nullptr);
      img = {};
    };
    destroy(s.l1);
    destroy(s.s5);
    for (LumNativeState::Img& img : s.retired) destroy(img);
    if (s.pa) dfn.vkDestroyPipeline(device, s.pa, nullptr);
    if (s.pb) dfn.vkDestroyPipeline(device, s.pb, nullptr);
    if (s.pl) dfn.vkDestroyPipelineLayout(device, s.pl, nullptr);
    if (s.dsl) dfn.vkDestroyDescriptorSetLayout(device, s.dsl, nullptr);
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);
    if (s.sampler) dfn.vkDestroySampler(device, s.sampler, nullptr);
    if (s.vs) dfn.vkDestroyShaderModule(device, s.vs, nullptr);
    if (s.fa) dfn.vkDestroyShaderModule(device, s.fa, nullptr);
    if (s.fb) dfn.vkDestroyShaderModule(device, s.fb, nullptr);
    if (s.qp) dfn.vkDestroyQueryPool(device, s.qp, nullptr);
    if (s.rb.buffer) DestroyNativeUploadBuffer(s.rb);
  }
  lum_native_.reset();
  quest_lum_native::SharedFeedback().ready.store(0, std::memory_order_relaxed);
  quest_lum_native::SharedFeedback().validated.store(0, std::memory_order_relaxed);
}
