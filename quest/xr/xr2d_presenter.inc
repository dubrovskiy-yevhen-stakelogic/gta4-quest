  // ---- XR2D: the XR-2 write as a draw ----
  // Included by quest_xr.cpp inside class Presenter (private), after xr_inflight_presenter.inc. Logic: xr2d_logic.h.
  // Off (debug.gta4.xr2_draw unset / 0 when the ring was created): xr2d_launch_ stays 0 and every hook is one int test
  // (SubmitCopy passes draw = nullptr: RecordCopy / PrerecordedCopy / PoolResetCopy are today's byte for byte; the
  // ring's create info is today's; no object or log line of this file; the only extra work is CreateRing's one read
  // of debug.gta4.xr2_draw and one ring_mutex lock in Xr2dAfterSwapchain).
  // On (launch 1 / 2): converter 1 = the G3 mode-3 table shader (xr_g3_srgb_hw.frag + an RGBA32F T table), converter
  // 2 = xr2d_srgb_view.frag (one fetch through an SRGB view of the MUTABLE ring). Objects are made at swapchain creation
  // (Xr2dAfterSwapchain, never on a live frame), each converter passes a real-size launch calibration (Xr2dCalibStep,
  // polled after xrEndFrame, 2 s trap) before its first live draw; G().mode / g3_mode_ stay 0 (G3Writes() false, XRW
  // unchanged). The XR-2 xr_ts pair is forced on for every draw submit (the draw's price; the trip reads it).
  // Fallback to today's copy: prop 0, capture, xr2_skip, every refusal of Xr2dDecide, a trip, a suspension.

  // The Vulkan values xr2d_logic.h's barrier chain uses (the host test reads the same numbers).
  static_assert(VK_IMAGE_LAYOUT_UNDEFINED == kXr2dLayoutUndefined && VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ==
                    kXr2dLayoutColor && VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL == kXr2dLayoutShaderRead &&
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL == kXr2dLayoutTransferSrc,
                "xr2d layouts");
  static_assert(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT == kXr2dStageTop &&
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT == kXr2dStageFragment &&
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT == kXr2dStageColorOutput &&
                    VK_PIPELINE_STAGE_TRANSFER_BIT == kXr2dStageTransfer,
                "xr2d stages");
  static_assert(VK_ACCESS_SHADER_READ_BIT == kXr2dAccessShaderRead &&
                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT == kXr2dAccessColorRead &&
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT == kXr2dAccessColorWrite &&
                    VK_ACCESS_TRANSFER_READ_BIT == kXr2dAccessTransferRead,
                "xr2d access");
  static_assert(sizeof(Xr2dPush) == sizeof(G3Push), "xr2d push = G3Push (the table shader's push block)");

  // The draw of one SubmitCopy (filled by Xr2dPrepare; RecordCopy's draw branch reads it).
  struct Xr2dDraw {
    int conv = kXr2dConvNone, neg = 0;
    int slot = -1;
    uint32_t image_index = 0;
    bool right = false;
    VkImage ring[2] = {};          // ring slot image L, R (mono: R = L)
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorSet set[2] = {};   // per source eye
    VkImageView view[2] = {};      // the target's SRGB view per layer
    Xr2dKey key;
  };

  // The launch calibration's objects (4.3). XR thread + its worker (pattern, compare); the GPU passes on xr_queue.
  struct Xr2dCalibJob {
    enum Stage : int { kNone = 0, kPattern, kGpu, kCompare, kDone, kFailed };
    int stage = kNone;
    int pass = 0, passes = 0;
    int pass_conv[3] = {};  // kXr2dConvTable, (kXr2dConvView), kXr2dNegSwap (= conv 1 with the swapped table)
    uint32_t w = 0, h = 0;
    XrwRect rect[2] = {};
    VkImage src = VK_NULL_HANDLE, tgt = VK_NULL_HANDLE;
    VkDeviceMemory src_memory = VK_NULL_HANDLE, tgt_memory = VK_NULL_HANDLE;
    VkImageView src_view[2] = {};  // UNORM, SRGB (launch 2)
    VkImageView tgt_view[2] = {};  // layer 0 / 1, SRGB
    G3Buffer staging, readback;
    VkDeviceSize off_fill = 0, off_table = 0, off_table7 = 0, off_ramp = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    VkDescriptorSet sets[3] = {};  // [0] src UNORM + T, [1] src SRGB + ramp SRGB, [2] src UNORM + T (127 <-> 128)
    std::thread worker;
    std::atomic<bool> worker_done{false};
    Xr2dCalibResult result[3];
    Xr2dCalibResult judge;  // the swap pass against the conv 1 pass (the conv 2 control: Xr2dCalibJudgeControl)
    std::chrono::steady_clock::time_point t0, submitted;  // calibration start, the last pass's submit
  };

  static constexpr uint32_t kXr2dTableRows = 257;  // row 256: byte -> T (as the G3 mode-3 table image)
  static constexpr VkDeviceSize kXr2dTableBytes = VkDeviceSize(256) * kXr2dTableRows * 16;
  static constexpr uint64_t kXr2dSliceNs = 250000000ull;  // bounded waits: 250 ms slices ...
  static constexpr int kXr2dSlices = 8;                   // ... up to 2 s
  static constexpr int64_t kXr2dCalibLimitMs = 2000;

  int xr2d_launch_ = 0;         // ring launch value (State::xr2d_launch): 0 = nothing here runs
  bool xr2d_mutable_ = false;   // the ring is MUTABLE + {UNORM, SRGB}
  bool xr2d_setup_ = false;     // Xr2dAfterSwapchain ran
  bool xr2d_failed_ = false;    // objects failed: copy path for the session (logged once)
  PFN_vkCmdSetScissor xr2d_scissor_ = nullptr;
  uint32_t xr2d_w_ = 0, xr2d_h_ = 0;  // the pipelines' fixed viewport (= ring = swapchain extent)
  VkShaderModule xr2d_vs_ = VK_NULL_HANDLE, xr2d_fs_table_ = VK_NULL_HANDLE, xr2d_fs_view_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout xr2d_set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout xr2d_layout_ = VK_NULL_HANDLE;
  VkPipeline xr2d_pipe_[kXr2dConvCount] = {};  // [1] table, [2] srgb view
  VkPipeline xr2d_pipe_neg_ = VK_NULL_HANDLE;  // conv 2 with kNeg (negs 2 / 7 only; built when first asked)
  bool xr2d_pipe_neg_failed_ = false;
  VkImage xr2d_table_[2] = {};  // [0] T, [1] T with 127 <-> 128 swapped (RGBA32F 256 x 257, SHADER_READ_ONLY)
  VkDeviceMemory xr2d_table_memory_[2] = {};
  VkImageView xr2d_table_view_[2] = {};
  VkImage xr2d_ramp_ = VK_NULL_HANDLE;  // launch 2: 256 x 1 R8G8B8A8_UNORM (i, i, i, i), MUTABLE + {UNORM, SRGB}
  VkDeviceMemory xr2d_ramp_memory_ = VK_NULL_HANDLE;
  VkImageView xr2d_ramp_view_ = VK_NULL_HANDLE;  // SRGB
  std::vector<VkImageView> xr2d_sc_views_;  // [image * 2 + layer]: SRGB 2D views of swapchain_ (its own format)
  // Ring views and sets: they live with the ring generation (rebuilt after Xr2Drain when it changes).
  uint64_t xr2d_ring_gen_ = 0;  // ring_generation_ of the views below (0: none)
  uint64_t xr2d_set_gen_ = 0;   // +1 per build (part of the pre-recorded key)
  bool xr2d_ring_ok_ = false;
  VkImage xr2d_ring_img_[kSlots][2] = {};          // [slot][eye] (fixed for the ring's life)
  VkImageView xr2d_ring_view_[kSlots][2][2] = {};  // [slot][eye][0 UNORM, 1 SRGB]
  VkDescriptorPool xr2d_ring_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet xr2d_sets_[kSlots][2][kXr2dSetVariants] = {};
  // Props (re-read every 1 s while launched).
  int64_t xr2d_next_read_ms_ = 0;
  int xr2d_prop_ = 0, xr2d_neg_ = 0;
  bool xr2d_check_outside_ = false, xr2d_check_full_ = false;
  uint32_t xr2d_trip_us_ = 0;
  // Decision, trip, stats.
  int xr2d_reason_ = -1;  // the last logged reason (-1: none yet)
  int xr2d_conv_live_ = 0;
  int xr2d_calib_[kXr2dConvCount] = {kXr2dCalibPending, kXr2dCalibPending, kXr2dCalibPending};
  Xr2dTrip xr2d_trip_;
  Xr2dTripConfig xr2d_trip_cfg_;
  Xr2dStats xr2d_st_;
  Xr2dDraw xr2d_draw_;
  bool xr2d_cur_draw_ = false;  // this SubmitCopy draws (Xr2Submitted / Xr2dSubmitted read it)
  int xr2d_last_conv_ = 0, xr2d_last_neg_ = 0;  // the last draw's key (Xr2dLatchGate: a key change drains)
  bool xr2d_no_pair_ = false;  // a draw found no XR-2 pair (xr_ts unavailable / pool too small): off for the launch
  int xr2d_check_stuck_rec_ = -1;  // latch: the record of a check whose bounded wait ran out (capture / check refused
                                   // until it is reaped: it still writes capture_buffer_, reads check_command_)
  // The single fence_ path (no latch): the pending submit is a draw, its submit time, its watchdog event fired.
  bool xr2d_pending_draw_ = false, xr2d_pending_reported_ = false;
  int64_t xr2d_pending_ms_ = 0;
  static constexpr int kXr2dPairs = quest_xr2::kMaxRecords + 2;  // XR-2 pairs: max(records, 2) (XrTsXr2Arm)
  bool xr2d_pair_draw_[kXr2dPairs] = {};  // the XR-2 xr_ts pair i wraps a draw
  // xr_check with a draw (7.1): the extra readbacks (ring pre, target pre) and the judged layers.
  bool xr2d_check_draw_ = false, xr2d_check_target_ = false;
  int xr2d_check_conv_ = 0, xr2d_check_neg_ = 0;
  uint32_t xr2d_check_n_ = 0;
  Xr2dLayer xr2d_check_l_[2];
  VkCommandBuffer xr2d_precheck_ = VK_NULL_HANDLE;  // from pool_
  Xr2dCalibJob xr2d_cal_;

  static int64_t Xr2dNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  // ---- props (1 s) ----
  void Xr2dReadProps(int64_t now_ms) {
    if (now_ms < xr2d_next_read_ms_) return;
    xr2d_next_read_ms_ = now_ms + 1000;
    const auto get = [](const char* name, char* text) { return __system_property_get(name, text) > 0; };
    char text[PROP_VALUE_MAX] = {};
    const int prop = get("debug.gta4.xr2_draw", text) && text[0] ? Xr2dParseDraw(text) : kXr2dDrawDefault;
    text[0] = 0;
    const int neg = get("debug.gta4.xr2_draw_neg", text) ? Xr2dParseNeg(text) : 0;
    text[0] = 0;
    xr2d_check_outside_ = get("debug.gta4.xr2d_check_outside", text) && Xr2dParseBool(text);
    text[0] = 0;
    xr2d_check_full_ = get("debug.gta4.xr2d_check_full", text) && Xr2dParseBool(text);
    text[0] = 0;
    const uint32_t trip_us = get("debug.gta4.xr2d_trip_us", text) ? Xr2dParseTripUs(text) : 0u;
    if (prop != xr2d_prop_) QLOG(ANDROID_LOG_WARN, "xr2d: debug.gta4.xr2_draw %d -> %d", xr2d_prop_, prop);
    if (neg != xr2d_neg_) QLOG(ANDROID_LOG_WARN, "xr2d: debug.gta4.xr2_draw_neg %d -> %d", xr2d_neg_, neg);
    if (trip_us != xr2d_trip_us_) {
      QLOG(ANDROID_LOG_WARN, "xr2d: debug.gta4.xr2d_trip_us %u (slow threshold %u us; drill only)", trip_us,
           trip_us ? trip_us : 4000u);
    }
    xr2d_prop_ = prop;
    xr2d_neg_ = neg;
    xr2d_trip_us_ = trip_us;
    xr2d_trip_cfg_.slow_us = trip_us ? double(trip_us) : Xr2dTripConfig{}.slow_us;
  }

  // ---- objects (swapchain creation) ----
  VkDescriptorSet Xr2dAllocSet(VkDescriptorPool pool, VkImageView source, VkImageView aux) {
    G3Fn& f = G().fn;
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &xr2d_set_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!source || !aux || f.AllocateDescriptorSets(S().device, &allocate, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {VK_NULL_HANDLE, aux, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t i = 0; i < 2; ++i) {
      writes[i].dstSet = set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      writes[i].pImageInfo = &images[i];
    }
    f.UpdateDescriptorSets(S().device, 2, writes, 0, nullptr);
    return set;
  }

  VkDescriptorPool Xr2dCreatePool(uint32_t sets) {
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets * 2};
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = sets;
    info.poolSizeCount = 1;
    info.pPoolSizes = &size;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (G().fn.CreateDescriptorPool(S().device, &info, nullptr, &pool) != VK_SUCCESS) return VK_NULL_HANDLE;
    return pool;
  }

  // An own copy of the srgb branch of G3CreatePipelines (xr_g3.inc): R8G8B8A8_SRGB attachment, dynamic rendering, blend
  // off, writeMask RGBA, 1 sample, viewport fixed at the ring extent (gl_FragCoord 1:1), the scissor DYNAMIC (the
  // renderArea per layer), no fragment-shading-rate state (raw gdpa functions: the stereo layer never injects VRS).
  bool Xr2dCreatePipeline(VkShaderModule fs, bool neg, VkPipeline* out) {
    State& s = S();
    G3Fn& f = G().fn;
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = xr2d_vs_;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    const VkBool32 neg_value = VK_TRUE;
    const VkSpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo spec{};
    spec.mapEntryCount = 1;
    spec.pMapEntries = &entry;
    spec.dataSize = sizeof(neg_value);
    spec.pData = &neg_value;
    if (neg) stages[1].pSpecializationInfo = &spec;  // xr2d_srgb_view.frag constant_id 0 = kNeg
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport{0.0f, 0.0f, float(xr2d_w_), float(xr2d_h_), 0.0f, 1.0f};
    VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.pViewports = &viewport;
    viewport_state.scissorCount = 1;  // pScissors ignored: dynamic
    const VkDynamicState dynamic_states[1] = {VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 1;
    dynamic.pDynamicStates = dynamic_states;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend_attachment{};  // blendEnable VK_FALSE
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                      VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    const VkFormat color_format = VK_FORMAT_R8G8B8A8_SRGB;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &color_format;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport_state;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = xr2d_layout_;
    if (f.CreateGraphicsPipelines(s.device, VK_NULL_HANDLE, 1, &info, nullptr, out) != VK_SUCCESS) {
      *out = VK_NULL_HANDLE;
      return false;
    }
    return true;
  }

  bool Xr2dCreatePipelines() {
    State& s = S();
    G3Fn& f = G().fn;
    const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule* out) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = bytes;
      info.pCode = code;
      return f.CreateShaderModule(s.device, &info, nullptr, out) == VK_SUCCESS;
    };
    if (!quest_nd::kXrG3SpvValid || !quest_nd::kXrG3SrgbSpvValid ||
        !module(quest_nd::kXrG3VsSpv, sizeof(quest_nd::kXrG3VsSpv), &xr2d_vs_) ||
        !module(quest_nd::kXrG3FsSrgbHwSpv, sizeof(quest_nd::kXrG3FsSrgbHwSpv), &xr2d_fs_table_)) {
      return false;
    }
    if (xr2d_mutable_ && !module(quest_nd::kXr2dFsSrgbViewSpv, sizeof(quest_nd::kXr2dFsSrgbViewSpv), &xr2d_fs_view_))
      return false;
    VkDescriptorSetLayoutBinding bindings[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
      bindings[i].binding = i;  // 0: the source (ring / calibration image), 1: T (conv 1) or the ramp (conv 2)
      bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      bindings[i].descriptorCount = 1;
      bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 2;
    set_info.pBindings = bindings;
    if (f.CreateDescriptorSetLayout(s.device, &set_info, nullptr, &xr2d_set_layout_) != VK_SUCCESS) return false;
    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(G3Push)};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &xr2d_set_layout_;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (f.CreatePipelineLayout(s.device, &layout_info, nullptr, &xr2d_layout_) != VK_SUCCESS) return false;
    if (!Xr2dCreatePipeline(xr2d_fs_table_, false, &xr2d_pipe_[kXr2dConvTable])) return false;
    if (xr2d_mutable_ && !Xr2dCreatePipeline(xr2d_fs_view_, false, &xr2d_pipe_[kXr2dConvView])) return false;
    return true;
  }

  // The conv-2 negative-control pipeline, first asked by a neg prop (debug only; one pipeline build on the XR thread).
  bool Xr2dEnsureNegPipeline() {
    if (xr2d_pipe_neg_) return true;
    if (xr2d_pipe_neg_failed_ || !xr2d_fs_view_) return false;
    const auto start = std::chrono::steady_clock::now();
    if (!Xr2dCreatePipeline(xr2d_fs_view_, true, &xr2d_pipe_neg_)) {
      xr2d_pipe_neg_failed_ = true;
      QLOG(ANDROID_LOG_ERROR, "xr2d: the conv-2 negative-control pipeline failed (negs 2 / 7 on conv 2 refused)");
      return false;
    }
    QLOG(ANDROID_LOG_WARN, "xr2d: conv-2 negative-control pipeline built in %.2f ms",
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return true;
  }

  bool Xr2dCreateImages() {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    info.extent = {256, kXr2dTableRows, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    for (int t = 0; t < 2; ++t) {
      if (!G3CreateImage(info, &xr2d_table_[t], &xr2d_table_memory_[t])) return false;
      xr2d_table_view_[t] = G3CreateView(xr2d_table_[t], VK_FORMAT_R32G32B32A32_SFLOAT, 0);
      if (!xr2d_table_view_[t]) return false;
    }
    if (!xr2d_mutable_) return true;
    const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
    VkImageFormatListCreateInfo list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    list.viewFormatCount = 2;
    list.pViewFormats = formats;
    info.pNext = &list;
    info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {256, 1, 1};
    if (!G3CreateImage(info, &xr2d_ramp_, &xr2d_ramp_memory_)) return false;
    xr2d_ramp_view_ = G3CreateView(xr2d_ramp_, VK_FORMAT_R8G8B8A8_SRGB, 0);
    return xr2d_ramp_view_ != VK_NULL_HANDLE;
  }

  void Xr2dDestroyRingObjects() {
    State& s = S();
    G3Fn& f = G().fn;
    if (xr2d_ring_pool_) f.DestroyDescriptorPool(s.device, xr2d_ring_pool_, nullptr);  // frees the sets
    xr2d_ring_pool_ = VK_NULL_HANDLE;
    for (int i = 0; i < kSlots; ++i)
      for (int e = 0; e < 2; ++e) {
        for (int v = 0; v < 2; ++v) {
          if (xr2d_ring_view_[i][e][v]) f.DestroyImageView(s.device, xr2d_ring_view_[i][e][v], nullptr);
          xr2d_ring_view_[i][e][v] = VK_NULL_HANDLE;
        }
        for (int v = 0; v < kXr2dSetVariants; ++v) xr2d_sets_[i][e][v] = VK_NULL_HANDLE;
        xr2d_ring_img_[i][e] = VK_NULL_HANDLE;
      }
    xr2d_ring_ok_ = false;
  }

  // The ring views (UNORM, + SRGB on a MUTABLE ring) and the sets of every (slot, eye, variant), for ring_generation_.
  // A new generation: Xr2Drain first (latch records name the old sets), then the old objects go (the single fence_ was
  // waited by CopyToSwapchain before SubmitCopy); pre-recorded buffers naming them are stale by the key's set_gen.
  bool Xr2dEnsureRing() {
    if (xr2d_ring_gen_ == ring_generation_) return xr2d_ring_ok_;
    State& s = S();
    if (xr2d_ring_gen_ != 0) {
      // (false only after a D1 wait error - a record may still name them: no rebuild now)
      if (!Xr2Drain(quest_xr2::kDrainRebuild)) return false;
      Xr2dDestroyRingObjects();
    }
    xr2d_ring_gen_ = ring_generation_;
    ++xr2d_set_gen_;
    VkImage (&images)[kSlots][2] = xr2d_ring_img_;
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      if (s.ring_generation != ring_generation_ || !s.width) return false;
      for (int i = 0; i < kSlots; ++i) {
        images[i][0] = s.slots[i].image;
        images[i][1] = s.slots[i].right;
      }
    }
    bool ok = true;
    for (int i = 0; ok && i < kSlots; ++i)
      for (int e = 0; ok && e < 2; ++e) {
        xr2d_ring_view_[i][e][0] = G3CreateView(images[i][e], VK_FORMAT_R8G8B8A8_UNORM, 0);
        ok = xr2d_ring_view_[i][e][0] != VK_NULL_HANDLE;
        if (ok && xr2d_mutable_) {
          xr2d_ring_view_[i][e][1] = G3CreateView(images[i][e], VK_FORMAT_R8G8B8A8_SRGB, 0);
          ok = xr2d_ring_view_[i][e][1] != VK_NULL_HANDLE;
        }
      }
    if (ok) {
      xr2d_ring_pool_ = Xr2dCreatePool(uint32_t(kSlots) * 2 * kXr2dSetVariants);
      ok = xr2d_ring_pool_ != VK_NULL_HANDLE;
    }
    for (int i = 0; ok && i < kSlots; ++i)
      for (int e = 0; ok && e < 2; ++e) {
        VkDescriptorSet* sets = xr2d_sets_[i][e];
        sets[0] = Xr2dAllocSet(xr2d_ring_pool_, xr2d_ring_view_[i][e][0], xr2d_table_view_[0]);
        sets[1] = Xr2dAllocSet(xr2d_ring_pool_, xr2d_ring_view_[i][e][0], xr2d_table_view_[1]);
        ok = sets[0] && sets[1];
        if (ok && xr2d_mutable_) {
          sets[2] = Xr2dAllocSet(xr2d_ring_pool_, xr2d_ring_view_[i][e][1], xr2d_ramp_view_);
          sets[3] = Xr2dAllocSet(xr2d_ring_pool_, xr2d_ring_view_[i][e][0], xr2d_ramp_view_);
          ok = sets[2] && sets[3];
        }
      }
    xr2d_ring_ok_ = ok;
    QLOG(ok ? ANDROID_LOG_WARN : ANDROID_LOG_ERROR, "xr2d: ring views / sets for ring gen %llu (set gen %llu)%s",
         (unsigned long long)ring_generation_, (unsigned long long)xr2d_set_gen_, ok ? "" : " FAILED");
    return ok;
  }

  // vr-sw-live C2 (xr_chains_logic.h): the second colour chain's images were appended to swapchain_images_ - SRGB views
  // for the new images only (the existing views stay: copies in flight may use them). false = XR2D off for the session
  // (the copy path then serves every image; the views made so far stay until Xr2dDestroy).
  bool Xr2dAppendViews() {
    if (!xr2d_launch_ || xr2d_failed_ || !xr2d_setup_) return true;
    const size_t have = xr2d_sc_views_.size() / 2;
    bool ok = true;
    xr2d_sc_views_.resize(swapchain_images_.size() * 2, VK_NULL_HANDLE);
    for (size_t i = have; ok && i < swapchain_images_.size(); ++i)
      for (uint32_t layer = 0; ok && layer < 2; ++layer) {
        xr2d_sc_views_[i * 2 + layer] = G3CreateView(swapchain_images_[i], VK_FORMAT_R8G8B8A8_SRGB, layer);
        ok = xr2d_sc_views_[i * 2 + layer] != VK_NULL_HANDLE;
      }
    if (!ok) {
      xr2d_failed_ = true;
      QLOG(ANDROID_LOG_ERROR, "xr2d: views of the second colour chain failed: off (%s) for the session",
           Xr2dReasonName(kXr2dOffObjects));
    }
    return ok;
  }

  // CreateSwapchain (QX 2378), independent of g3_mode_: every device object of XR2D, then the calibration starts. Only
  // on a launch whose ring was made with SAMPLED (State::xr2d_launch, presenter thread at ring creation).
  void Xr2dAfterSwapchain() {
    State& s = S();
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      xr2d_launch_ = s.xr2d_launch;
      xr2d_mutable_ = s.xr2d_mutable;
    }
    if (!xr2d_launch_) return;
    G3Fn& f = G().fn;
    if (xr2d_setup_) {  // a re-created swapchain (G3 paths only, where XR2D is refused): new SRGB views
      for (VkImageView v : xr2d_sc_views_)
        if (v) f.DestroyImageView(s.device, v, nullptr);
      xr2d_sc_views_.clear();
    }
    const bool first = !xr2d_setup_;
    xr2d_setup_ = true;
    if (g3_mode_ != 0) {
      QLOG(ANDROID_LOG_WARN, "xr2d: launch %d but debug.gta4.xr_g3 %d: off (%s)", xr2d_launch_, g3_mode_,
           Xr2dReasonName(kXr2dOffG3));
      return;
    }
    if (ring_width_ != swapchain_width_ || ring_height_ != swapchain_height_) {
      QLOG(ANDROID_LOG_WARN, "xr2d: ring %ux%u != swapchain %ux%u: off (%s)", ring_width_, ring_height_,
           swapchain_width_, swapchain_height_, Xr2dReasonName(kXr2dOffExtent));
      return;
    }
    const auto start = std::chrono::steady_clock::now();
    bool ok = !xr2d_failed_ && G3LoadFunctions();
    if (ok && !xr2d_scissor_) {
      xr2d_scissor_ = reinterpret_cast<PFN_vkCmdSetScissor>(s.vk.gdpa(s.device, "vkCmdSetScissor"));
      ok = xr2d_scissor_ != nullptr;
    }
    if (ok && first) {
      xr2d_w_ = ring_width_;
      xr2d_h_ = ring_height_;
      ok = Xr2dCreatePipelines() && Xr2dCreateImages();
    }
    xr2d_sc_views_.assign(swapchain_images_.size() * 2, VK_NULL_HANDLE);
    for (size_t i = 0; ok && i < swapchain_images_.size(); ++i)
      for (uint32_t layer = 0; ok && layer < 2; ++layer) {
        xr2d_sc_views_[i * 2 + layer] = G3CreateView(swapchain_images_[i], VK_FORMAT_R8G8B8A8_SRGB, layer);
        ok = xr2d_sc_views_[i * 2 + layer] != VK_NULL_HANDLE;
      }
    if (ok && first) ok = Xr2dEnsureRing();
    if (!ok) {
      xr2d_failed_ = true;
      for (int& verdict : xr2d_calib_) verdict = kXr2dCalibFail;  // (no calibration: the reason reads as a FAIL)
      QLOG(ANDROID_LOG_ERROR, "xr2d: objects failed at swapchain creation: off (%s) for the session",
           Xr2dReasonName(kXr2dOffObjects));
      return;
    }
    if (first) Xr2dCalibStart();
    QLOG(ANDROID_LOG_WARN,
         "xr2d: launch %d, ring +SAMPLED%s, %ux%u, swapchain %zu images; pipelines conv1%s, objects in %.2f ms; "
         "calibration %s",
         xr2d_launch_, xr2d_mutable_ ? "+MUTABLE" : "", xr2d_w_, xr2d_h_, swapchain_images_.size(),
         xr2d_mutable_ ? " conv2" : "",
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
         xr2d_cal_.stage == Xr2dCalibJob::kPattern ? "started" : "NOT started");
  }

  // ---- record ----
  void Xr2dEmitBarriers(VkCommandBuffer command, const Xr2dBarrierCall& call, VkImage target, const VkImage ring[2]) {
    VkImageMemoryBarrier barriers[2];
    for (uint32_t i = 0; i < call.count && i < 2; ++i) {
      const Xr2dBarrier& b = call.b[i];
      const VkImage image = b.image == kXr2dImgTarget ? target : (b.image == kXr2dImgRingL ? ring[0] : ring[1]);
      barriers[i] = ImageBarrier(image, VkAccessFlags(b.src_access), VkAccessFlags(b.dst_access),
                                 VkImageLayout(b.old_layout), VkImageLayout(b.new_layout), b.layers);
    }
    S().vk.CmdPipelineBarrier(command, VkPipelineStageFlags(call.src_stage), VkPipelineStageFlags(call.dst_stage), 0, 0,
                              nullptr, 0, nullptr, call.count, barriers);
  }

  // The passes of one target (live and calibration): per layer BeginRendering on its SRGB view with renderArea =
  // scissor = the layer's area, DONT_CARE / STORE (every renderArea pixel is overwritten), one fullscreen triangle.
  void Xr2dRecordLayers(VkCommandBuffer command, const VkImageView views[2], const Xr2dLayer* layers, uint32_t n,
                        VkPipeline pipeline, const VkDescriptorSet sets[2], int conv, int neg) {
    G3Fn& f = G().fn;
    for (uint32_t i = 0; i < n; ++i) {
      const Xr2dLayer& l = layers[i];
      if (XrwEmpty(l.area)) continue;
      VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      attachment.imageView = views[l.layer];
      attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      const VkRect2D area{{l.area.x0, l.area.y0}, {uint32_t(l.area.x1 - l.area.x0), uint32_t(l.area.y1 - l.area.y0)}};
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rendering.renderArea = area;
      rendering.layerCount = 1;
      rendering.colorAttachmentCount = 1;
      rendering.pColorAttachments = &attachment;
      f.CmdBeginRendering(command, &rendering);
      xr2d_scissor_(command, 0, 1, &area);
      f.CmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      f.CmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, xr2d_layout_, 0, 1, &sets[l.src_eye], 0,
                              nullptr);
      const Xr2dPush push = Xr2dPushFor(conv, neg, l);
      f.CmdPushConstants(command, xr2d_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
      f.CmdDraw(command, 3, 1, 0, 0);
      f.CmdEndRendering(command);
    }
  }

  // RecordCopy's draw branch (4.4): (a) target + (b) ring barriers, the layer passes, (f) ring + (g) target barriers.
  // `win` = XRW's layer rects (nullptr: the whole extent, the target's old layout UNDEFINED as the copy's).
  void Xr2dRecordDraw(VkCommandBuffer command, VkImage target, const XrwRect* win, const Xr2dDraw& dr) {
    Xr2dLayer layers[2];
    const uint32_t n = Xr2dRects(win, xr2d_w_, xr2d_h_, dr.right, dr.neg, layers);
    const bool distinct = dr.right && dr.ring[1] != dr.ring[0];
    Xr2dBarrierCall calls[2];
    for (uint32_t i = 0, k = Xr2dBarriersBefore(win != nullptr, distinct, calls); i < k; ++i)
      Xr2dEmitBarriers(command, calls[i], target, dr.ring);
    Xr2dRecordLayers(command, dr.view, layers, n, dr.pipeline, dr.set, dr.conv, dr.neg);
    for (uint32_t i = 0, k = Xr2dBarriersAfter(distinct, calls); i < k; ++i)
      Xr2dEmitBarriers(command, calls[i], target, dr.ring);
  }

  // ---- the decision (SubmitCopy; fence_ / this record free) ----
  void Xr2dLogReason(int reason, int conv) {
    if (reason == xr2d_reason_ && (reason != kXr2dOn || conv == xr2d_conv_live_)) return;
    if (reason == kXr2dOn) {
      QLOG(ANDROID_LOG_WARN, "xr2d: on conv=%d (neg %d)", conv, xr2d_neg_);
    } else {
      QLOG(ANDROID_LOG_WARN, "xr2d: off (%s)", Xr2dReasonName(reason));
    }
    xr2d_reason_ = reason;
    xr2d_conv_live_ = reason == kXr2dOn ? conv : 0;
  }

  bool Xr2dObjectsFor(int conv, int neg, int index, uint32_t image_index, bool right, Xr2dDraw* out) {
    if (xr2d_failed_ || !Xr2dEnsureRing() || index < 0 || index >= kSlots) return false;
    if (size_t(image_index) * 2 + 1 >= xr2d_sc_views_.size()) return false;
    const bool neg_pipe = Xr2dUsesNegPipeline(conv, neg);
    if (neg_pipe && !Xr2dEnsureNegPipeline()) return false;
    const int variant = Xr2dSetVariant(conv, neg);
    Xr2dDraw& d = *out;
    d = Xr2dDraw{};
    d.conv = conv;
    d.neg = neg;
    d.slot = index;
    d.image_index = image_index;
    d.right = right;
    d.pipeline = neg_pipe ? xr2d_pipe_neg_ : xr2d_pipe_[conv];
    d.set[0] = xr2d_sets_[index][0][variant];
    d.set[1] = right ? xr2d_sets_[index][1][variant] : d.set[0];
    d.view[0] = xr2d_sc_views_[size_t(image_index) * 2];
    d.view[1] = xr2d_sc_views_[size_t(image_index) * 2 + 1];
    d.ring[0] = xr2d_ring_img_[index][0];
    d.ring[1] = right ? xr2d_ring_img_[index][1] : d.ring[0];
    d.key.conv = uint8_t(conv);
    d.key.neg = uint8_t(neg);
    d.key.set_gen = xr2d_set_gen_;
    return d.pipeline && d.set[0] && d.set[1] && d.view[0] && d.view[1] && d.ring[0] && d.ring[1];
  }

  // nullptr = today's copy (every refusal of 8.5 / 4.5, logged once per change).
  const Xr2dDraw* Xr2dPrepare(int index, uint32_t image_index, int sc, bool capture, bool right) {
    const int64_t now_ms = Xr2dNowMs();
    Xr2dReadProps(now_ms);
    if (xr2d_trip_.Tick(now_ms, xr2d_trip_cfg_) == kXr2dTripRearm)
      QLOG(ANDROID_LOG_WARN, "xr2d: re-armed (no fence event for %lld s)", (long long)(xr2d_trip_cfg_.rearm_ms / 1000));
    Xr2dDecideIn in;
    in.launch = xr2d_launch_;
    in.prop = xr2d_prop_;
    in.mutable_ring = xr2d_mutable_;
    for (int c = 0; c < kXr2dConvCount; ++c) in.calib[c] = xr2d_calib_[c];
    in.objects_ok = true;  // checked below, only when everything else says draw
    in.capture = capture;
    in.skip = Xr2Skip();
    in.sc = sc;
    in.extent_equal = ring_width_ == swapchain_width_ && ring_height_ == swapchain_height_ && xr2d_w_ == ring_width_ &&
                      xr2d_h_ == ring_height_;
    in.g3_mode = g3_mode_;
    in.post_oracle = REXCVAR_GET(gta4_quest_nd_post_oracle);
    in.tripped = xr2d_trip_.tripped;
    in.suspended = xr2d_trip_.suspended;
    in.ts_ok = !xr2d_no_pair_;
    Xr2dDecision decision = Xr2dDecide(in);
    if (decision.conv != kXr2dConvNone &&
        !Xr2dObjectsFor(decision.conv, xr2d_neg_, index, image_index, right, &xr2d_draw_)) {
      in.objects_ok = false;
      decision = Xr2dDecide(in);
    }
    Xr2dLogReason(decision.reason, decision.conv);
    return decision.conv != kXr2dConvNone ? &xr2d_draw_ : nullptr;
  }

  // ---- trip / watchdog (8.2 - 8.4) ----
  void Xr2dTripLog(Xr2dTripEvent event, double us) {
    switch (event) {
      case kXr2dTripHard:
      case kXr2dTripSlow:
      case kXr2dTripFence:
        ++xr2d_st_.trips;
        QLOG(ANDROID_LOG_ERROR, "xr2d: TRIPPED (%s) %.2f ms; copy path for this launch", Xr2dTripKindName(event),
             us * 1e-3);
        break;
      case kXr2dTripSuspend:
        ++xr2d_st_.suspends;
        QLOG(ANDROID_LOG_ERROR, "xr2d: SUSPENDED (fence age %.0f ms); copies until re-armed (%lld s without an event)",
             us * 1e-3, (long long)(xr2d_trip_cfg_.rearm_ms / 1000));
        break;
      default:
        break;
    }
  }
  // An XR-2 pair was read (ns < 0: unavailable / bad): a draw's feeds the trip; a copy's (timed only while
  // gta4_quest_xr_ts is on) is the same line's baseline for a hot 0 <-> conv A/B.
  void Xr2dNoteNs(double ns, bool draw) {
    if (!(ns >= 0.0)) return;
    const double us = ns * 1e-3;
    if (!draw) {
      xr2d_st_.copy_pairs.Add(us);
      return;
    }
    xr2d_st_.pairs.Add(us);
    Xr2dTripLog(xr2d_trip_.NotePair(us, xr2d_trip_cfg_), us);
  }
  // The single-fence path: pair `pair` (XrTsXr2Finished) finished.
  void Xr2dNotePair(int pair, double ns) {
    if (pair < 0 || pair >= kXr2dPairs) return;
    Xr2dNoteNs(ns, xr2d_pair_draw_[pair]);
    xr2d_pair_draw_[pair] = false;
  }
  void Xr2dFenceEvent(double age_ms) {
    Xr2dTripLog(xr2d_trip_.FenceEvent(Xr2dNowMs(), age_ms * 1e3), age_ms * 1e3);
  }
  // Frame, single fence_ still pending (copy_busy): a draw pending > 500 ms is a fence event (once per submit).
  void Xr2dWatchPending() {
    if (!xr2d_pending_draw_ || xr2d_pending_reported_) return;
    const int64_t now = Xr2dNowMs();
    if (!Xr2dWatchdogFires(xr2d_pending_ms_, now, xr2d_trip_cfg_)) return;
    xr2d_pending_reported_ = true;
    Xr2dFenceEvent(double(now - xr2d_pending_ms_));
  }
  // Xr2FrameReap (latch): every pending draw record older than 500 ms (once per record). D1 [R1-1]: an in-flight
  // record's XR-2 waits its pair's XR-1 on the GPU: its age counts from max(submit, XR-1 seen done) and not at all
  // before (the XR-1 wait is D1's own trip, DlTripCheck).
  void Xr2dWatchRecords() {
    const int64_t now_ns = M29MonoNs();
    for (int r = 0; r < xr2_ring_.Size(); ++r) {
      const quest_xr2::Record& rec = xr2_ring_.At(r);
      Xr2Rec& own = xr2_[r];
      if (!rec.pending || !own.xr2d || own.xr2d_reported) continue;
      int64_t base = rec.submit_ns;
      if (own.dl) [[unlikely]] {
        DlXr1Seen(own);
        base = quest_dl::DlXr2AgeBase(true, rec.submit_ns, own.dl_xr1_seen_ns);
        if (base <= 0) continue;
      }
      const int64_t age_ms = (now_ns - base) / 1000000;
      if (age_ms <= xr2d_trip_cfg_.watchdog_ms) continue;
      own.xr2d_reported = true;
      Xr2dFenceEvent(double(age_ms));
    }
  }
  // 8.4: a wait for a fence whose submit drew: 250 ms slices up to 2 s; false = timed out (a fence event fired, and the
  // submit is marked reported so the watchdog does not count the same stall again). record: its latch record (-1: the
  // single fence_ path).
  bool Xr2dBoundedWait(VkFence fence, int record) {
    State& s = S();
    for (int i = 0; i < kXr2dSlices; ++i) {
      const VkResult r = s.vk.WaitForFences(s.device, 1, &fence, VK_TRUE, kXr2dSliceNs);
      if (r == VK_SUCCESS) return true;
      if (r != VK_TIMEOUT) break;
    }
    if (record >= 0 && record < quest_xr2::kMaxRecords) {
      xr2_[record].xr2d_reported = true;
    } else if (xr2d_pending_draw_) {
      xr2d_pending_reported_ = true;
    }
    Xr2dFenceEvent(double(kXr2dSlices) * double(kXr2dSliceNs) * 1e-6);
    return false;
  }
  // The latch's pending draw records waited (8.4): every not-yet-reported one in 250 ms slices, 2 s for all of them
  // together; reported ones (their event fired) only polled when poll_reported. false = not all done (a timeout fires
  // one fence event and marks every pending draw record reported: one stall, one event).
  bool Xr2dWaitDraws(bool poll_reported) {
    State& s = S();
    Device& d = s.vk;
    int slices = 0;
    for (int r = 0; r < xr2_ring_.Size(); ++r) {
      const quest_xr2::Record& rec = xr2_ring_.At(r);
      Xr2Rec& own = xr2_[r];
      if (!rec.pending || !own.xr2d) continue;
      if (own.xr2d_reported) {
        if (poll_reported && d.GetFenceStatus(s.device, own.fence) != VK_SUCCESS) return false;
        continue;
      }
      for (;;) {
        const VkResult w = d.WaitForFences(s.device, 1, &own.fence, VK_TRUE, kXr2dSliceNs);
        if (w == VK_SUCCESS) break;
        if (w != VK_TIMEOUT || ++slices >= kXr2dSlices) {
          const int64_t now_ns = M29MonoNs();
          int64_t oldest = now_ns;
          for (int q = 0; q < xr2_ring_.Size(); ++q) {
            const quest_xr2::Record& other = xr2_ring_.At(q);
            if (!other.pending || !xr2_[q].xr2d) continue;
            xr2_[q].xr2d_reported = true;
            oldest = std::min<int64_t>(oldest, other.submit_ns);
          }
          Xr2dFenceEvent(double(now_ns - oldest) * 1e-6);
          return false;
        }
      }
    }
    return true;
  }
  // CopyToSwapchain (latch), before this copy takes a record: a copy that will Xr2Drain (capture, check, prerec mode
  // 0 / 2 or a switch) or go stale on the plan-A set behind pending draw records (draw -> copy after a suspension or a
  // trip, a hot conv / neg change) waits for those draws first, bounded (8.4). false = skip this XR frame (no new
  // image; the slot goes back, the records keep theirs): never an unbounded wait behind a slow draw on this path.
  // Steady draws (same key, nothing to drain) pass with no wait.
  bool Xr2dLatchGate() {
    bool any = false, old = false;
    for (int r = 0; r < xr2_ring_.Size(); ++r) {
      if (!xr2_ring_.At(r).pending || !xr2_[r].xr2d) continue;
      any = true;
      old = old || xr2_[r].xr2d_reported;
    }
    if (!any) return true;
    Xr2dReadProps(Xr2dNowMs());
    const bool drains = old || xr2d_trip_.suspended || xr2d_trip_.tripped || xr2d_prop_ != xr2d_last_conv_ ||
                        xr2d_neg_ != xr2d_last_neg_ || prerec_mode_ != 1 || PrerecMode() != 1 || CaptureRequested() ||
                        (check_swapchain_ && CheckRequested());
    if (!drains) return true;
    return Xr2dWaitDraws(true);
  }
  // SubmitCopy after a successful submit (launched only): counters, the pending draw of the single fence, the pair.
  void Xr2dSubmitted(int ts_pair) {
    if (xr2d_cur_draw_) {
      ++xr2d_st_.draws;
    } else {
      ++xr2d_st_.copies;
    }
    if (!Xr2Latch()) {
      xr2d_pending_draw_ = xr2d_cur_draw_;
      xr2d_pending_reported_ = false;
      xr2d_pending_ms_ = Xr2dNowMs();
    }
    if (ts_pair >= 0 && ts_pair < kXr2dPairs) xr2d_pair_draw_[ts_pair] = xr2d_cur_draw_;
    if (xr2d_cur_draw_) {
      xr2d_last_conv_ = xr2d_draw_.conv;
      xr2d_last_neg_ = xr2d_draw_.neg;
    }
  }
  // SubmitCopy: a forced draw got no XR-2 pair (xr_ts unavailable, its pool failed or is too small for the latch):
  // without the pair there is no hard / slow trip, so XR2D goes off for the launch (logged by the next decision).
  void Xr2dNoPair() {
    if (!xr2d_no_pair_) QLOG(ANDROID_LOG_ERROR, "xr2d: no XR-2 timestamp pair for a draw; copy path for this launch");
    xr2d_no_pair_ = true;
  }

  // ---- xr_check with a draw (7.1) ----
  // Before the copy buffer in the same submit: ring slot L / R (the "ring pre") into capture images 4 / 5 and, with
  // debug.gta4.xr2d_check_outside 1 under XRW, the target's layers (COLOR_ATTACHMENT, kept) into images 6 / 7.
  VkCommandBuffer Xr2dRecordPrecheck(VkImage target, VkImage ring_left, VkImage ring_right, bool right, bool outside) {
    State& s = S();
    Device& d = s.vk;
    if (!xr2d_precheck_) {
      VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      command_info.commandPool = pool_;
      command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      command_info.commandBufferCount = 1;
      if (d.AllocateCommandBuffers(s.device, &command_info, &xr2d_precheck_) != VK_SUCCESS) {
        xr2d_precheck_ = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
      }
    }
    const VkCommandBuffer command = xr2d_precheck_;
    d.ResetCommandBuffer(command, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) return VK_NULL_HANDLE;
    const VkDeviceSize image_size = VkDeviceSize(ring_width_) * ring_height_ * 4;
    VkBufferImageCopy readback{};
    readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    readback.imageExtent = {ring_width_, ring_height_, 1};
    readback.bufferOffset = image_size * 4;
    d.CmdCopyImageToBuffer(command, ring_left, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, capture_buffer_, 1, &readback);
    if (right) {
      readback.bufferOffset = image_size * 5;
      d.CmdCopyImageToBuffer(command, ring_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, capture_buffer_, 1, &readback);
    }
    if (outside) {
      // (src ALL_COMMANDS / MEMORY_WRITE as RecordCheck: ordered after every earlier write of this image on xr_queue)
      VkImageMemoryBarrier to_source =
          ImageBarrier(target, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2);
      d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                           0, nullptr, 1, &to_source);
      for (uint32_t layer = 0; layer < 2; ++layer) {
        readback.bufferOffset = image_size * (6 + layer);
        readback.imageSubresource.baseArrayLayer = layer;
        d.CmdCopyImageToBuffer(command, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, capture_buffer_, 1, &readback);
      }
      // Back to COLOR_ATTACHMENT (contents kept) before the draw's own (a) barrier (CA -> CA under XRW).
      VkImageMemoryBarrier to_color =
          ImageBarrier(target, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2);
      d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &to_color);
    }
    if (d.EndCommandBuffer(command) != VK_SUCCESS) return VK_NULL_HANDLE;
    return command;
  }

  // WriteCheck of a check that drew: ring pre == post, outside kept, the control verdict of a neg (in-process counts).
  // Returns the " xr2d=.. ring_prepost=.. outside=.." tail of the "XR check" line; *fail: pre / post or outside differ.
  std::string Xr2dCheckJudge(bool right, const size_t differ[2], bool* fail) {
    Xr2dCheckIn in;
    in.capture = static_cast<const uint8_t*>(capture_mapped_);
    in.w = ring_width_;
    in.h = ring_height_;
    in.right = right;
    in.target_judged = xr2d_check_target_;
    in.layers = xr2d_check_l_;
    in.n = xr2d_check_n_;
    in.conv = xr2d_check_conv_;
    in.neg = xr2d_check_neg_;
    for (int eye = 0; eye < 2; ++eye) {
      in.judged[eye] = xrw_check_win_ ? xrw_check2_[eye] : XrwFull(ring_width_, ring_height_);
      in.differ[eye] = differ[eye];
    }
    const Xr2dCheckOut out = Xr2dJudgeCheck(in);
    if (out.control >= 0) {
      const Xr2dControlIn& c = out.control_in;
      QLOG(ANDROID_LOG_WARN,
           "XR check %u xr2d control: conv %d neg %d drawn L %d R %d differ L %zu R %zu, expected 127/128 L %zu R %zu, "
           "poke in rect L %d R %d, outside L %zu R %zu (%s) -> %s",
           check_count_, xr2d_check_conv_, xr2d_check_neg_, int(c.drawn[0]), int(c.drawn[1]), differ[0], differ[1],
           c.expected_swap[0], c.expected_swap[1], int(c.poke_in_rect[0]), int(c.poke_in_rect[1]), out.outside_diff[0],
           out.outside_diff[1], out.outside, Xr2dControlName(out.control));
    }
    *fail = out.fail;
    char tail[160];
    std::snprintf(tail, sizeof(tail), " xr2d=%d neg=%d ring_prepost=%s outside=%s", xr2d_check_conv_, xr2d_check_neg_,
                  out.prepost ? "equal" : "DIFF", out.outside);
    xr2d_check_draw_ = false;
    return tail;
  }

  // ---- launch calibration (4.3): non-blocking, polled after xrEndFrame ----
  void Xr2dCalibJoin() {
    if (xr2d_cal_.worker.joinable()) xr2d_cal_.worker.join();
  }
  template <typename Fn>
  void Xr2dCalibRunWorker(int stage, Fn fn) {
    Xr2dCalibJob& c = xr2d_cal_;
    Xr2dCalibJoin();
    c.worker_done.store(false, std::memory_order_relaxed);
    c.stage = stage;
    c.worker = std::thread([fn, &c]() {
      fn();
      c.worker_done.store(true, std::memory_order_release);
    });
  }
  // Only when the GPU is done with them (a finished pass, or after DeviceWaitIdle: Xr2dDestroy).
  void Xr2dCalibDestroy() {
    State& s = S();
    Device& d = s.vk;
    Xr2dCalibJob& c = xr2d_cal_;
    Xr2dCalibJoin();
    G3Fn& f = G().fn;
    if (c.pool) d.DestroyCommandPool(s.device, c.pool, nullptr);
    if (c.fence) d.DestroyFence(s.device, c.fence, nullptr);
    if (c.descriptors && f.DestroyDescriptorPool) f.DestroyDescriptorPool(s.device, c.descriptors, nullptr);
    for (int i = 0; i < 2; ++i) {
      if (c.src_view[i] && f.DestroyImageView) f.DestroyImageView(s.device, c.src_view[i], nullptr);
      if (c.tgt_view[i] && f.DestroyImageView) f.DestroyImageView(s.device, c.tgt_view[i], nullptr);
      c.src_view[i] = c.tgt_view[i] = VK_NULL_HANDLE;
    }
    if (c.src) d.DestroyImage(s.device, c.src, nullptr);
    if (c.src_memory) d.FreeMemory(s.device, c.src_memory, nullptr);
    if (c.tgt) d.DestroyImage(s.device, c.tgt, nullptr);
    if (c.tgt_memory) d.FreeMemory(s.device, c.tgt_memory, nullptr);
    G3DestroyBuffer(c.staging);
    G3DestroyBuffer(c.readback);
    c.src = c.tgt = VK_NULL_HANDLE;
    c.src_memory = c.tgt_memory = VK_NULL_HANDLE;
    c.pool = VK_NULL_HANDLE;
    c.command = VK_NULL_HANDLE;
    c.fence = VK_NULL_HANDLE;
    c.descriptors = VK_NULL_HANDLE;
    for (VkDescriptorSet& set : c.sets) set = VK_NULL_HANDLE;
  }
  void Xr2dCalibFail(const char* why, bool gpu_may_run) {
    Xr2dCalibJob& c = xr2d_cal_;
    Xr2dCalibJoin();
    for (int conv = 1; conv < kXr2dConvCount; ++conv)
      if (xr2d_calib_[conv] == kXr2dCalibPending) xr2d_calib_[conv] = kXr2dCalibFail;
    c.stage = Xr2dCalibJob::kFailed;
    QLOG(ANDROID_LOG_ERROR, "xr2d calib FAIL (%s): XR-2 stays a copy%s", why,
         gpu_may_run ? " (objects kept until the device is idle)" : "");
    if (!gpu_may_run) Xr2dCalibDestroy();
  }

  void Xr2dCalibStart() {
    State& s = S();
    Device& d = s.vk;
    Xr2dCalibJob& c = xr2d_cal_;
    c.t0 = std::chrono::steady_clock::now();
    c.w = xr2d_w_;
    c.h = xr2d_h_;
    Xr2dCalibRects(c.w, c.h, c.rect);
    c.passes = 0;
    c.pass_conv[c.passes++] = kXr2dConvTable;
    if (xr2d_mutable_) c.pass_conv[c.passes++] = kXr2dConvView;
    c.pass_conv[c.passes++] = kXr2dNegSwap;  // conv 1 with the swapped table: the calibration control
    c.pass = 0;
    for (Xr2dCalibResult& r : c.result) r = Xr2dCalibResult{};
    c.judge = Xr2dCalibResult{};
    const VkDeviceSize image_size = VkDeviceSize(c.w) * c.h * 4;
    const auto align = [](VkDeviceSize v) { return (v + 255) & ~VkDeviceSize(255); };
    c.off_fill = align(image_size);
    c.off_table = align(c.off_fill + image_size * 2);
    c.off_table7 = c.off_table + kXr2dTableBytes;
    c.off_ramp = c.off_table7 + kXr2dTableBytes;
    const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
    VkImageFormatListCreateInfo list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    list.viewFormatCount = 2;
    list.pViewFormats = formats;
    // Source: ring-extent UNORM, SAMPLED | TRANSFER_DST (+ MUTABLE and the list for conv 2, as the ring).
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {c.w, c.h, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (xr2d_mutable_) {
      info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
      info.pNext = &list;
    }
    bool ok = G3CreateImage(info, &c.src, &c.src_memory);
    // Target: real size (the driver picks the live pass's GMEM / sysmem mode), 2 layers, R8G8B8A8_SRGB.
    VkImageCreateInfo tgt_info = info;
    tgt_info.flags = 0;
    tgt_info.pNext = nullptr;
    tgt_info.format = VK_FORMAT_R8G8B8A8_SRGB;
    tgt_info.arrayLayers = 2;
    tgt_info.usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (ok) ok = G3CreateImage(tgt_info, &c.tgt, &c.tgt_memory);
    if (ok) {
      c.src_view[0] = G3CreateView(c.src, VK_FORMAT_R8G8B8A8_UNORM, 0);
      ok = c.src_view[0] != VK_NULL_HANDLE;
      if (ok && xr2d_mutable_) {
        c.src_view[1] = G3CreateView(c.src, VK_FORMAT_R8G8B8A8_SRGB, 0);
        ok = c.src_view[1] != VK_NULL_HANDLE;
      }
      for (uint32_t l = 0; ok && l < 2; ++l) {
        c.tgt_view[l] = G3CreateView(c.tgt, VK_FORMAT_R8G8B8A8_SRGB, l);
        ok = c.tgt_view[l] != VK_NULL_HANDLE;
      }
    }
    // Readback: images 0 / 1 = the conv 1 pass (kept for the conv 2 control), 2 / 3 = the later passes.
    ok = ok && G3CreateBuffer(c.staging, c.off_ramp + 256 * 4) && G3CreateBuffer(c.readback, image_size * 4);
    if (ok) {
      c.descriptors = Xr2dCreatePool(3);
      ok = c.descriptors != VK_NULL_HANDLE;
    }
    if (ok) {
      c.sets[0] = Xr2dAllocSet(c.descriptors, c.src_view[0], xr2d_table_view_[0]);
      c.sets[2] = Xr2dAllocSet(c.descriptors, c.src_view[0], xr2d_table_view_[1]);
      ok = c.sets[0] && c.sets[2];
      if (ok && xr2d_mutable_) {
        c.sets[1] = Xr2dAllocSet(c.descriptors, c.src_view[1], xr2d_ramp_view_);
        ok = c.sets[1] != VK_NULL_HANDLE;
      }
    }
    if (ok) {
      VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
      pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
      pool_info.queueFamilyIndex = s.family;
      ok = d.CreateCommandPool(s.device, &pool_info, nullptr, &c.pool) == VK_SUCCESS;
      VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      allocate.commandPool = c.pool;
      allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      allocate.commandBufferCount = 1;
      ok = ok && d.AllocateCommandBuffers(s.device, &allocate, &c.command) == VK_SUCCESS;
      VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
      ok = ok && d.CreateFence(s.device, &fence_info, nullptr, &c.fence) == VK_SUCCESS;
    }
    if (!ok) {
      Xr2dCalibFail("objects", false);
      return;
    }
    // Worker: the source pattern, the 0x5A fill of both layers, T and T(127 <-> 128) (row 256 = XrG3SrgbF0(c, b);
    // rows 0..255 unused, zero), the ramp (i, i, i, i).
    Xr2dCalibJob* job = &c;
    Xr2dCalibRunWorker(Xr2dCalibJob::kPattern, [job]() {
      auto* base = static_cast<uint8_t*>(job->staging.mapped);
      const size_t image_size = size_t(job->w) * job->h * 4;
      Xr2dCalibPattern(base, job->w, job->h);
      std::memset(base + job->off_fill, kXr2dFill, image_size * 2);
      for (int t = 0; t < 2; ++t) {
        auto* table = reinterpret_cast<float*>(base + (t ? job->off_table7 : job->off_table));
        std::memset(table, 0, size_t(kXr2dTableBytes));
        for (uint32_t b = 0; b < 256; ++b) {
          const uint32_t from = t ? Xr2dSwap127(uint8_t(b)) : b;
          for (uint32_t ch = 0; ch < 4; ++ch) table[(size_t(256) * 256 + b) * 4 + ch] = XrG3SrgbF0(ch, from);
        }
      }
      uint8_t* ramp = base + job->off_ramp;
      for (uint32_t i = 0; i < 256; ++i) ramp[i * 4 + 0] = ramp[i * 4 + 1] = ramp[i * 4 + 2] = ramp[i * 4 + 3] = uint8_t(i);
    });
  }

  // One GPU pass: (pass 0: the uploads of the source, both tables and the ramp, left SHADER_READ_ONLY), the 0x5A
  // prefill of both target layers, the layer passes with the live pipeline of the pass's converter over the unaligned
  // per-layer rects, the readback of both layers. Submitted on xr_queue with the calibration fence, never waited.
  // The readback image pair of a pass: conv 1's at 0 / 1 (read again by the swap pass's conv 2 control), others 2 / 3.
  static uint32_t Xr2dCalibReadbackBase(int conv_id) { return conv_id == kXr2dConvTable ? 0u : 2u; }
  bool Xr2dCalibSubmit() {
    State& s = S();
    Device& d = s.vk;
    Xr2dCalibJob& c = xr2d_cal_;
    const int conv_id = c.pass_conv[c.pass];
    const int conv = conv_id == kXr2dNegSwap ? kXr2dConvTable : conv_id;
    const VkDeviceSize image_size = VkDeviceSize(c.w) * c.h * 4;
    const VkCommandBuffer command = c.command;
    if (d.ResetCommandBuffer(command, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) return false;
    if (c.pass == 0) {
      VkImageMemoryBarrier up[4];
      uint32_t n = 0;
      for (VkImage image : {c.src, xr2d_table_[0], xr2d_table_[1], xr2d_ramp_}) {
        if (image)
          up[n++] = ImageBarrier(image, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      }
      d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                           0, nullptr, n, up);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {c.w, c.h, 1};
      d.CmdCopyBufferToImage(command, c.staging.buffer, c.src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      region.imageExtent = {256, kXr2dTableRows, 1};
      region.bufferOffset = c.off_table;
      d.CmdCopyBufferToImage(command, c.staging.buffer, xr2d_table_[0], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                             &region);
      region.bufferOffset = c.off_table7;
      d.CmdCopyBufferToImage(command, c.staging.buffer, xr2d_table_[1], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                             &region);
      if (xr2d_ramp_) {
        region.imageExtent = {256, 1, 1};
        region.bufferOffset = c.off_ramp;
        d.CmdCopyBufferToImage(command, c.staging.buffer, xr2d_ramp_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &region);
      }
      for (uint32_t i = 0; i < n; ++i) {
        up[i].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        up[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        up[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        up[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      }
      d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                           nullptr, 0, nullptr, n, up);
    }
    // The prefill: a buffer copy of 0x5A bytes (not a clear, which would be sRGB-encoded).
    VkImageMemoryBarrier to_dst =
        ImageBarrier(c.tgt, c.pass == 0 ? 0 : VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                     c.pass == 0 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_dst);
    for (uint32_t l = 0; l < 2; ++l) {
      VkBufferImageCopy fill{};
      fill.bufferOffset = c.off_fill + image_size * l;
      fill.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1};
      fill.imageExtent = {c.w, c.h, 1};
      d.CmdCopyBufferToImage(command, c.staging.buffer, c.tgt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &fill);
    }
    VkImageMemoryBarrier to_color =
        ImageBarrier(c.tgt, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &to_color);
    Xr2dLayer layers[2];
    for (uint32_t l = 0; l < 2; ++l) {
      layers[l].area = layers[l].copy = c.rect[l];
      layers[l].layer = l;
      layers[l].src_eye = 0;
    }
    const int set_index = conv_id == kXr2dNegSwap ? 2 : (conv == kXr2dConvView ? 1 : 0);
    const VkDescriptorSet sets[2] = {c.sets[set_index], c.sets[set_index]};
    Xr2dRecordLayers(command, c.tgt_view, layers, 2, xr2d_pipe_[conv], sets, conv, kXr2dNegNone);
    VkImageMemoryBarrier to_source =
        ImageBarrier(c.tgt, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &to_source);
    for (uint32_t l = 0; l < 2; ++l) {
      VkBufferImageCopy region{};
      region.bufferOffset = image_size * (Xr2dCalibReadbackBase(conv_id) + l);
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1};
      region.imageExtent = {c.w, c.h, 1};
      d.CmdCopyImageToBuffer(command, c.tgt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.readback.buffer, 1, &region);
    }
    VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0,
                         nullptr, 0, nullptr);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (d.EndCommandBuffer(command) != VK_SUCCESS || d.ResetFences(s.device, 1, &c.fence) != VK_SUCCESS ||
        d.QueueSubmit(s.xr_queue, 1, &submit, c.fence) != VK_SUCCESS) {
      return false;
    }
    c.stage = Xr2dCalibJob::kGpu;
    c.submitted = std::chrono::steady_clock::now();
    return true;
  }

  void Xr2dCalibFinish() {
    Xr2dCalibJob& c = xr2d_cal_;
    int table_pass = -1, view_pass = -1, swap_pass = -1;
    for (int p = 0; p < c.passes; ++p) {
      if (c.pass_conv[p] == kXr2dConvTable) table_pass = p;
      if (c.pass_conv[p] == kXr2dConvView) view_pass = p;
      if (c.pass_conv[p] == kXr2dNegSwap) swap_pass = p;
    }
    const Xr2dCalibResult sw = swap_pass >= 0 ? c.result[swap_pass] : Xr2dCalibResult{};
    // conv 1's control: T(127 <-> 128) against the source (every inside byte). conv 2's: the same pass against conv 1's
    // own output over the bytes conv 1 got right (Xr2dCalibJudgeControl), so a raw-f0 inexactness that fails conv 1
    // (H0a: "fixes 0/1024", f0 exact on today's Quest 3) does not take conv 2 down with it.
    const Xr2dCalibResult& jc = c.judge;
    const bool control_ok[kXr2dConvCount] = {false, swap_pass >= 0 && sw.ControlOk(), swap_pass >= 0 && jc.ControlOk()};
    const auto line = [&](int conv, int pass) {
      const Xr2dCalibResult& r = c.result[pass];
      const bool pass_ok = r.Pass() && control_ok[conv];  // a control that catches nothing proves nothing
      xr2d_calib_[conv] = pass_ok ? kXr2dCalibPass : kXr2dCalibFail;
      const Xr2dCalibResult& k = conv == kXr2dConvTable ? sw : jc;
      char neg7[128];
      std::snprintf(neg7, sizeof(neg7), "neg7 %llu/%llu over %llu/%llu outside kept %llu/%llu (%s)",
                    (unsigned long long)k.changed_in, (unsigned long long)k.expected_swap,
                    (unsigned long long)k.in_ok, (unsigned long long)k.in_n, (unsigned long long)k.out_ok,
                    (unsigned long long)k.out_n, control_ok[conv] ? "CONTROL_OK" : "CONTROL_FAILED");
      QLOG(pass_ok ? ANDROID_LOG_WARN : ANDROID_LOG_ERROR,
           "xr2d calib conv=%d %s in %llu/%llu outside kept %llu/%llu %s; %ux%u rects L %d..%d/%d..%d R %d..%d/%d..%d, "
           "%.0f ms since start",
           conv, pass_ok ? "PASS" : "FAIL", (unsigned long long)r.in_ok, (unsigned long long)r.in_n,
           (unsigned long long)r.out_ok, (unsigned long long)r.out_n, neg7, c.w, c.h, c.rect[0].x0, c.rect[0].x1,
           c.rect[0].y0, c.rect[0].y1, c.rect[1].x0, c.rect[1].x1, c.rect[1].y0, c.rect[1].y1,
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c.t0).count());
    };
    if (table_pass >= 0) line(kXr2dConvTable, table_pass);
    if (view_pass >= 0) line(kXr2dConvView, view_pass);
    c.stage = Xr2dCalibJob::kDone;
    Xr2dCalibDestroy();  // the GPU finished every pass (its fence was seen signalled)
  }

  // Frame, after xrEndFrame: one non-blocking step (launched only).
  void Xr2dCalibStep() {
    Xr2dCalibJob& c = xr2d_cal_;
    switch (c.stage) {
      case Xr2dCalibJob::kPattern:
        if (!c.worker_done.load(std::memory_order_acquire)) return;
        Xr2dCalibJoin();
        if (!Xr2dCalibSubmit()) Xr2dCalibFail("record / submit", false);
        return;
      case Xr2dCalibJob::kGpu: {
        const VkResult status = S().vk.GetFenceStatus(S().device, c.fence);
        if (status == VK_SUCCESS) {
          const int pass = c.pass;
          const bool swap = c.pass_conv[pass] == kXr2dNegSwap;
          Xr2dCalibJob* job = &c;
          const uint32_t base = Xr2dCalibReadbackBase(c.pass_conv[pass]);
          Xr2dCalibRunWorker(Xr2dCalibJob::kCompare, [job, pass, swap, base]() {
            const auto* src = static_cast<const uint8_t*>(job->staging.mapped);
            const auto* readback = static_cast<const uint8_t*>(job->readback.mapped);
            const uint8_t* tgt = readback + size_t(job->w) * job->h * 4 * base;
            const size_t image_size = size_t(job->w) * job->h * 4;
            Xr2dCalibResult r, judge;
            for (uint32_t l = 0; l < 2; ++l) {
              r.Add(Xr2dCalibJudgeLayer(src, tgt + image_size * l, job->w, job->h, job->rect[l], swap));
              if (swap)  // conv 1's own pass (images 0 / 1) as the reference: the conv 2 control
                judge.Add(Xr2dCalibJudgeControl(src, readback + image_size * l, tgt + image_size * l, job->w, job->h,
                                                job->rect[l]));
            }
            job->result[pass] = r;
            if (swap) job->judge = judge;
          });
          return;
        }
        if (status != VK_NOT_READY) {
          Xr2dCalibFail("fence status", true);
          return;
        }
        const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                                  c.submitted)
                               .count();
        if (ms > kXr2dCalibLimitMs) Xr2dCalibFail("a GPU pass not done in 2 s", true);
        return;
      }
      case Xr2dCalibJob::kCompare:
        if (!c.worker_done.load(std::memory_order_acquire)) return;
        Xr2dCalibJoin();
        if (++c.pass < c.passes) {
          if (!Xr2dCalibSubmit()) Xr2dCalibFail("record / submit", false);
          return;
        }
        Xr2dCalibFinish();
        return;
      default:
        return;
    }
  }

  // ---- report / teardown ----
  // The "xr2d line:" body (launched only; "" otherwise): the 5 s window, reset.
  std::string Xr2dReport() {
    if (!xr2d_launch_) return std::string();
    char line[320];
    Xr2dFormatReport(line, sizeof(line), xr2d_reason_ == kXr2dOn, xr2d_conv_live_, xr2d_neg_,
                     Xr2dReasonToken(xr2d_reason_ < 0 ? kXr2dOffProp : xr2d_reason_), xr2d_st_);
    xr2d_st_.Reset();
    return line;
  }

  // Destroy, after DeviceWaitIdle and before the swapchain goes (its SRGB views): every XR2D object.
  void Xr2dDestroy() {
    State& s = S();
    Xr2dCalibJoin();
    if (!xr2d_setup_ || !s.device) return;
    Xr2dCalibDestroy();
    G3Fn& f = G().fn;
    if (!f.DestroyImageView) return;  // functions never loaded: nothing was made
    Xr2dDestroyRingObjects();
    for (VkImageView v : xr2d_sc_views_)
      if (v) f.DestroyImageView(s.device, v, nullptr);
    xr2d_sc_views_.clear();
    for (int t = 0; t < 2; ++t) {
      if (xr2d_table_view_[t]) f.DestroyImageView(s.device, xr2d_table_view_[t], nullptr);
      if (xr2d_table_[t]) s.vk.DestroyImage(s.device, xr2d_table_[t], nullptr);
      if (xr2d_table_memory_[t]) s.vk.FreeMemory(s.device, xr2d_table_memory_[t], nullptr);
      xr2d_table_view_[t] = VK_NULL_HANDLE;
      xr2d_table_[t] = VK_NULL_HANDLE;
      xr2d_table_memory_[t] = VK_NULL_HANDLE;
    }
    if (xr2d_ramp_view_) f.DestroyImageView(s.device, xr2d_ramp_view_, nullptr);
    if (xr2d_ramp_) s.vk.DestroyImage(s.device, xr2d_ramp_, nullptr);
    if (xr2d_ramp_memory_) s.vk.FreeMemory(s.device, xr2d_ramp_memory_, nullptr);
    xr2d_ramp_view_ = VK_NULL_HANDLE;
    xr2d_ramp_ = VK_NULL_HANDLE;
    xr2d_ramp_memory_ = VK_NULL_HANDLE;
    for (VkPipeline& p : xr2d_pipe_) {
      if (p) f.DestroyPipeline(s.device, p, nullptr);
      p = VK_NULL_HANDLE;
    }
    if (xr2d_pipe_neg_) f.DestroyPipeline(s.device, xr2d_pipe_neg_, nullptr);
    xr2d_pipe_neg_ = VK_NULL_HANDLE;
    if (xr2d_layout_) f.DestroyPipelineLayout(s.device, xr2d_layout_, nullptr);
    if (xr2d_set_layout_) f.DestroyDescriptorSetLayout(s.device, xr2d_set_layout_, nullptr);
    for (VkShaderModule m : {xr2d_vs_, xr2d_fs_table_, xr2d_fs_view_})
      if (m) f.DestroyShaderModule(s.device, m, nullptr);
    xr2d_layout_ = VK_NULL_HANDLE;
    xr2d_set_layout_ = VK_NULL_HANDLE;
    xr2d_vs_ = xr2d_fs_table_ = xr2d_fs_view_ = VK_NULL_HANDLE;
    xr2d_precheck_ = VK_NULL_HANDLE;  // (pool_ frees it)
    xr2d_setup_ = false;
    xr2d_launch_ = 0;
  }
