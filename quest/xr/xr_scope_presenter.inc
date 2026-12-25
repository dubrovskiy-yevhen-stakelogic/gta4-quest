// Vr-scope: the RDR1 VR sniper scope lens in the XR presenter. Included inside class Presenter (quest_xr.cpp, after
// xr_hud_presenter.inc). The math is xr_scope_logic.h (host-tested); the shaders xr_scope.vert / .frag
// (quest/tools/nd/build_xr_scope_shaders.sh).
//
// Per XR copy while a sniper rifle (type 16 / 17) is in a VR hand on foot in first person with WEAPON AIM RDR1
// (quest_xr::SetScopeWeapon from gta4_vr_weapon.cpp FireFrame, fresh < 250 ms), after the eye copy and the HUD cover, in
// its own command buffer (one per latch record, as the HUD: quest_hud.h HudCmdSlot):
//   1. the source eye's ring image (TRANSFER_SRC after the copy), a <= 512 x 512 square around the barrel's vanishing
//      point -> scope_lens_ (UNORM, private; RDR1 ScopePass.cpp:796-806);
//   2. each eye whose plan draws: dynamic rendering into a 2D SRGB view of the swapchain image's eye layer, render area
//      and scissor = the disc's bounds (RDR1 :677-691), 6 vertices, alpha blend (RDR1 :808-829);
//   3. GPU timestamps around 1 + 2 (the "gpu lens" / "full" numbers of the 5 s line).
// Nothing is allocated per frame. Debug: <files>/xr_scope_dump_request -> the next engaged copy also draws into a private
// UNORM copy of both eye images (RAW pipeline) and writes xr_scope_<n>_L.ppm / _R.ppm + xr_scope_<n>.txt.
// Props (polled once a second; empty = the VR menu rows, HANDS & WEAPONS > SCOPE ...):
//   debug.gta4.vr_scope 0 = no lens (and LT not withheld); vr_scope_zoom <x10> (RDR1 .zoom 40 = 4x, 15..150);
//   vr_scope_full 0/1; vr_scope_full_dist <cm 4..30>; vr_scope_lens "fwd up right radius" (mm);
//   vr_scope_eyebox "in out back" (mm, RDR1 .eyebox; default 0 = off); vr_scope_reticle 0/1; vr_scope_bright <%>;
//   vr_scope_native 1 = the game's own scope kept (LT passes; RDR1 .native 1); vr_scope_fake <type> = the lens on the
//   right grip whatever is held (tests); vr_scope_log 1 = the 5 s line also while disengaged.

  // ---- state ----
  quest_scope::Tuning scope_tuning_;
  bool scope_enabled_ = true;   // debug.gta4.vr_scope != 0
  bool scope_native_ = false;   // debug.gta4.vr_scope_native 1
  int scope_fake_ = 0;          // debug.gta4.vr_scope_fake
  bool scope_log_ = false;
  int64_t scope_next_read_ms_ = 0, scope_next_line_ms_ = 0;
  quest_scope::Stats scope_stats_;
  int scope_last_weapon_ = -1, scope_last_hand_ = -1;
  quest_scope::Latch scope_latch_;       // aim / FULL ZOOM hysteresis across pairs
  int64_t scope_latch_ms_ = 0;           // the last pair it saw
  int64_t scope_weapon_ms_ = 0;          // the last pair with a sniper in the hand
  bool scope_supported_ = false;         // the support hand bends the barrel
  quest_scope::GunWait scope_gun_wait_;  // since when the rifle is in the hand
  bool scope_steady_ = true;             // debug.gta4.vr_scope_steady (LocateHands)
  // The player looks through the scope (LocateHands steadies the holding hand).
  bool ScopeAiming() const { return scope_latch_.aim && SteadyMs() - scope_latch_ms_ < 250; }
  bool scope_failed_ = false, scope_built_ = false;
  VkCommandBuffer scope_cmds_[kHudCmds] = {};
  bool scope_cmd_ts_[kHudCmds] = {};    // this slot's last submit wrote its timestamps
  bool scope_cmd_full_[kHudCmds] = {};  // ... with a FULL ZOOM eye
  VkQueryPool scope_ts_pool_ = VK_NULL_HANDLE;
  VkImage scope_lens_ = VK_NULL_HANDLE;
  VkDeviceMemory scope_lens_mem_ = VK_NULL_HANDLE;
  VkImageView scope_lens_view_ = VK_NULL_HANDLE;
  VkSampler scope_sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout scope_set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool scope_desc_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet scope_set_ = VK_NULL_HANDLE;
  VkPipelineLayout scope_layout_ = VK_NULL_HANDLE;
  VkShaderModule scope_vs_ = VK_NULL_HANDLE, scope_fs_ = VK_NULL_HANDLE;
  VkPipeline scope_pipe_ = VK_NULL_HANDLE;      // SRGB attachment (the swapchain view)
  VkPipeline scope_pipe_raw_ = VK_NULL_HANDLE;  // UNORM attachment (the dump image)
  PFN_vkCreateSampler scope_create_sampler_ = nullptr;
  PFN_vkDestroySampler scope_destroy_sampler_ = nullptr;
  PFN_vkCmdSetViewport scope_set_viewport_ = nullptr;
  PFN_vkCmdSetScissor scope_set_scissor_ = nullptr;
  struct ScopeView {
    VkImage image = VK_NULL_HANDLE;
    uint32_t layer = 0;
    VkImageView view = VK_NULL_HANDLE;
  };
  std::vector<ScopeView> scope_views_;  // SRGB 2D views of the swapchain images' eye layers (made once per image)
  // dump (debug request only)
  VkImage scope_dump_img_ = VK_NULL_HANDLE;
  VkDeviceMemory scope_dump_img_mem_ = VK_NULL_HANDLE;
  VkImageView scope_dump_views_[2] = {};
  VkBuffer scope_dump_buf_ = VK_NULL_HANDLE;
  VkDeviceMemory scope_dump_mem_ = VK_NULL_HANDLE;
  void* scope_dump_mapped_ = nullptr;
  bool scope_dump_rec_ = false, scope_pending_ = false;
  int scope_dumps_ = 0;
  std::string scope_dump_text_;

  // ---- props / menu, once a second (XR thread, Frame) ----
  int ScopeParseInts(const char* text, int* v, int n) {
    int k = 0;
    const char* p = text;
    while (k < n && p && *p) {
      char* end = nullptr;
      const long x = std::strtol(p, &end, 10);
      if (end == p) break;
      v[k++] = int(x);
      p = end;
      while (*p == ' ' || *p == ',') ++p;
    }
    return k;
  }
  void ScopeTick() {
    const int64_t now = quest_hud::SteadyMs();
    if (now >= scope_next_read_ms_) {
      scope_next_read_ms_ = now + (menu::LiveCalibration() ? 60 : 1000);  // (its scope rows move the lens at once)
      namespace qs = quest_scope;
      char text[PROP_VALUE_MAX] = {};
      const auto prop = [&](const char* name) { return __system_property_get(name, text) > 0 && text[0]; };
      qs::Tuning t;
      t.zoom = qs::kZoomSteps[std::clamp(menu::Setting("scope_zoom", qs::kZoomDefault), 0, int(std::size(qs::kZoomSteps)) - 1)];
      t.full_on = menu::Setting("scope_full", 1) != 0;
      t.full_back_m = qs::FullDistM(menu::Setting("scope_full_dist", qs::kFullDistDefault));
      t.fwd_m = qs::FwdM(menu::Setting("scope_fwd", qs::kFwdDefault));
      t.up_m = qs::UpM(menu::Setting("scope_up", qs::kUpDefault));
      t.right_m = qs::RightM(menu::Setting("scope_right", qs::kRightDefault));
      t.radius_m = qs::SizeM(menu::Setting("scope_size", qs::kSizeDefault));
      int v[4];
      scope_enabled_ = !(prop("debug.gta4.vr_scope") && text[0] == '0');
      if (prop("debug.gta4.vr_scope_zoom")) t.zoom = std::clamp(std::atoi(text), 15, 150) / 10.0;
      if (prop("debug.gta4.vr_scope_full")) t.full_on = text[0] != '0';
      if (prop("debug.gta4.vr_scope_full_dist")) t.full_back_m = std::clamp(std::atoi(text), 4, 30) / 100.0;
      if (prop("debug.gta4.vr_scope_lens") && ScopeParseInts(text, v, 4) == 4) {
        t.fwd_m = std::clamp(v[0], -300, 300) / 1000.0;
        t.up_m = std::clamp(v[1], -300, 300) / 1000.0;
        t.right_m = std::clamp(v[2], -300, 300) / 1000.0;
        t.radius_m = std::clamp(v[3], 4, 60) / 1000.0;
      }
      if (prop("debug.gta4.vr_scope_eyebox") && ScopeParseInts(text, v, 3) == 3) {
        t.box_in_m = std::clamp(v[0], 0, 200) / 1000.0;
        t.box_out_m = std::max(t.box_in_m + 0.001, std::clamp(v[1], 0, 300) / 1000.0);
        t.box_back_m = std::clamp(v[2], 10, 1000) / 1000.0;
      }
      if (prop("debug.gta4.vr_scope_reticle")) t.reticle = text[0] != '0';
      if (prop("debug.gta4.vr_scope_bright")) t.bright = std::clamp(std::atoi(text), 10, 400) / 100.0;
      scope_native_ = prop("debug.gta4.vr_scope_native") && text[0] == '1';
      scope_fake_ = prop("debug.gta4.vr_scope_fake") ? std::atoi(text) : 0;
      scope_steady_ = !(prop("debug.gta4.vr_scope_steady") && text[0] == '0');
      scope_log_ = prop("debug.gta4.vr_scope_log") && text[0] == '1';
      scope_tuning_ = t;
      // the pad side (TouchPad mapping, this thread): LT withheld while the lens is on a VR-held sniper
      S().scope_lt_gate.store(scope_enabled_ && !scope_native_, std::memory_order_relaxed);
      if (prop("debug.gta4.vr_scope_dump") || ScopeDumpRequested()) scope_dump_want_ = true;
    }
    if (now < scope_next_line_ms_) return;
    scope_next_line_ms_ = now + 5000;
    scope_stats_.withheld = S().scope_withheld.exchange(0, std::memory_order_relaxed);
    const bool any = scope_stats_.frames || scope_stats_.skip_pose || scope_stats_.skip_gate || scope_stats_.withheld;
    if (any || scope_log_) {
      char line[1300];
      quest_scope::FormatLine(line, sizeof(line), scope_stats_, scope_tuning_, scope_last_weapon_, scope_last_hand_);
      QLOG(ANDROID_LOG_WARN, "%s%s%s", line, scope_native_ ? " | NATIVE (game scope kept)" : "",
           scope_fake_ ? " | FAKE weapon" : "");
    }
    scope_stats_ = quest_scope::Stats{};
  }
  bool scope_dump_want_ = false;
  bool ScopeDumpRequested() {
    struct stat info;
    return stat((S().files_dir + "/xr_scope_dump_request").c_str(), &info) == 0;
  }

  // ---- the weapon gate: (type, hand) or false ----
  bool ScopeWeapon(int* type, int* hand) {
    if (scope_fake_ > 0) {
      *type = scope_fake_;
      *hand = 1;
      return true;
    }
    State& s = S();
    const int64_t age = SteadyMs() - s.scope_ms.load(std::memory_order_acquire);
    *type = s.scope_type.load(std::memory_order_relaxed);
    *hand = s.scope_hand.load(std::memory_order_relaxed);
    const int64_t now = SteadyMs();
    if (age >= 0 && age < 250 && quest_scope::SniperType(*type) && (*hand == 0 || *hand == 1)) {
      scope_weapon_ms_ = now;
      return true;
    }
    if (scope_weapon_ms_ && now - scope_weapon_ms_ < 150) {  // a camera frame without the weapon does not blink the lens
      *type = scope_last_weapon_;
      *hand = scope_last_hand_;
      return true;
    }
    return false;
  }

  // The rifle as drawn for this pair's own head sample, else the newest fresh one (the rifle keeps still in the grip).
  bool ScopeGunOf(uint32_t serial, int type, int hand, ScopeGun* out, bool* own) {
    State& s = S();
    const int64_t now = SteadyMs();
    std::lock_guard<std::mutex> lock(s.scope_gun_mutex);
    const ScopeGun* best = nullptr;
    *own = false;
    for (const ScopeGun& g : s.scope_guns) {
      if (!g.ms || g.type != type || g.hand != hand) continue;
      if (g.serial == serial && now - g.ms < 1000) {
        best = &g;
        *own = true;
        break;
      }
      if (now - g.ms < 250 && (!best || g.ms > best->ms)) best = &g;
    }
    if (best) *out = *best;
    return best != nullptr;
  }

  // ---- lazy build (XR thread); false = no lens this session (logged once) ----
  bool ScopeEnsure() {
    if (scope_built_) return !scope_failed_;
    scope_built_ = true;
    State& s = S();
    Device& d = s.vk;
    const auto fail = [&](const char* what) {
      QLOG(ANDROID_LOG_ERROR, "XR scope: %s failed; no sniper scope lens this session", what);
      scope_failed_ = true;
      return false;
    };
    if (!quest_nd::kXrScopeSpvValid || !G3LoadFunctions()) return fail("functions");
    G3Fn& f = G().fn;
    scope_create_sampler_ = reinterpret_cast<PFN_vkCreateSampler>(s.vk.gdpa(s.device, "vkCreateSampler"));
    scope_destroy_sampler_ = reinterpret_cast<PFN_vkDestroySampler>(s.vk.gdpa(s.device, "vkDestroySampler"));
    scope_set_viewport_ = reinterpret_cast<PFN_vkCmdSetViewport>(s.vk.gdpa(s.device, "vkCmdSetViewport"));
    scope_set_scissor_ = reinterpret_cast<PFN_vkCmdSetScissor>(s.vk.gdpa(s.device, "vkCmdSetScissor"));
    if (!scope_create_sampler_ || !scope_destroy_sampler_ || !scope_set_viewport_ || !scope_set_scissor_)
      return fail("sampler / dynamic state functions");
    // the lens image (UNORM = the ring images: the copy keeps the stored sRGB-encoded bytes)
    if (!HudCreateImage(quest_scope::kLensSize, quest_scope::kLensSize, 1, &scope_lens_, &scope_lens_mem_,
                        VK_IMAGE_USAGE_SAMPLED_BIT))
      return fail("lens image");
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = scope_lens_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_UNORM;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (f.CreateImageView(s.device, &view, nullptr, &scope_lens_view_) != VK_SUCCESS) {
      scope_lens_view_ = VK_NULL_HANDLE;
      return fail("lens view");
    }
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 0.0f;
    if (scope_create_sampler_(s.device, &sampler, nullptr, &scope_sampler_) != VK_SUCCESS) {
      scope_sampler_ = VK_NULL_HANDLE;
      return fail("sampler");
    }
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 1;
    set_info.pBindings = &binding;
    if (f.CreateDescriptorSetLayout(s.device, &set_info, nullptr, &scope_set_layout_) != VK_SUCCESS) {
      scope_set_layout_ = VK_NULL_HANDLE;
      return fail("set layout");
    }
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 1;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &pool_size;
    if (f.CreateDescriptorPool(s.device, &pool_info, nullptr, &scope_desc_pool_) != VK_SUCCESS) {
      scope_desc_pool_ = VK_NULL_HANDLE;
      return fail("descriptor pool");
    }
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = scope_desc_pool_;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &scope_set_layout_;
    if (f.AllocateDescriptorSets(s.device, &alloc, &scope_set_) != VK_SUCCESS) {
      scope_set_ = VK_NULL_HANDLE;
      return fail("descriptor set");
    }
    VkDescriptorImageInfo image_info{scope_sampler_, scope_lens_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = scope_set_;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image_info;
    f.UpdateDescriptorSets(s.device, 1, &write, 0, nullptr);
    const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule* out) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = bytes;
      info.pCode = code;
      if (f.CreateShaderModule(s.device, &info, nullptr, out) == VK_SUCCESS) return true;
      *out = VK_NULL_HANDLE;
      return false;
    };
    if (!module(quest_nd::kXrScopeVsSpv, sizeof(quest_nd::kXrScopeVsSpv), &scope_vs_) ||
        !module(quest_nd::kXrScopeFsSpv, sizeof(quest_nd::kXrScopeFsSpv), &scope_fs_))
      return fail("shader modules");
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                   uint32_t(sizeof(quest_scope::Push))};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &scope_set_layout_;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (f.CreatePipelineLayout(s.device, &layout_info, nullptr, &scope_layout_) != VK_SUCCESS) {
      scope_layout_ = VK_NULL_HANDLE;
      return fail("pipeline layout");
    }
    if (!ScopePipeline(VK_FORMAT_R8G8B8A8_SRGB, &scope_pipe_) || !ScopePipeline(VK_FORMAT_R8G8B8A8_UNORM, &scope_pipe_raw_))
      return fail("pipelines");
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = uint32_t(kHudCmds);
    if (d.AllocateCommandBuffers(s.device, &command_info, scope_cmds_) != VK_SUCCESS) {
      for (VkCommandBuffer& c : scope_cmds_) c = VK_NULL_HANDLE;
      return fail("command buffers");
    }
    // GPU time (no failure: the lens works without it)
    if (XrTsEnsureDevice() && XrTsDev().valid_bits) {
      VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      q.queryType = VK_QUERY_TYPE_TIMESTAMP;
      q.queryCount = uint32_t(2 * kHudCmds);
      if (XrTsDev().CreateQueryPool(s.device, &q, nullptr, &scope_ts_pool_) != VK_SUCCESS) scope_ts_pool_ = VK_NULL_HANDLE;
    }
    QLOG(ANDROID_LOG_WARN, "XR scope: lens ready (copy %ux%u, ring %ux%u, gpu time %s)", quest_scope::kLensSize,
         quest_scope::kLensSize, ring_width_, ring_height_, scope_ts_pool_ ? "on" : "off");
    return true;
  }
  bool ScopePipeline(VkFormat format, VkPipeline* out) {
    State& s = S();
    G3Fn& f = G().fn;
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = scope_vs_;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = scope_fs_;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dyn;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    // (no depth clamp needed: the corners carry z = 0 <= w)
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;  // RDR1 ScopePass.cpp:808-829 (SRC_ALPHA / ONE_MINUS_SRC_ALPHA)
    blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;  // (alpha not written: mask below)
    blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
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
    info.layout = scope_layout_;
    if (f.CreateGraphicsPipelines(s.device, VK_NULL_HANDLE, 1, &info, nullptr, out) == VK_SUCCESS) return true;
    *out = VK_NULL_HANDLE;
    return false;
  }
  // An SRGB 2D view of one eye layer of a swapchain image (made once; the images live as long as the swapchain).
  VkImageView ScopeTargetView(VkImage image, uint32_t layer) {
    for (const ScopeView& v : scope_views_)
      if (v.image == image && v.layer == layer) return v.view;
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_SRGB;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (G().fn.CreateImageView(S().device, &info, nullptr, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    scope_views_.push_back({image, layer, view});
    return view;
  }
  bool ScopeEnsureDump() {
    if (scope_dump_mapped_) return true;
    State& s = S();
    if (!HudCreateImage(ring_width_, ring_height_, 2, &scope_dump_img_, &scope_dump_img_mem_,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
      return false;
    for (uint32_t eye = 0; eye < 2; ++eye) {
      VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      info.image = scope_dump_img_;
      info.viewType = VK_IMAGE_VIEW_TYPE_2D;
      info.format = VK_FORMAT_R8G8B8A8_UNORM;
      info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, eye, 1};
      if (G().fn.CreateImageView(s.device, &info, nullptr, &scope_dump_views_[eye]) != VK_SUCCESS) return false;
    }
    const VkDeviceSize bytes = VkDeviceSize(ring_width_) * ring_height_ * 4 * 2 +
                               VkDeviceSize(quest_scope::kLensSize) * quest_scope::kLensSize * 4;
    return HudCreateBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &scope_dump_buf_, &scope_dump_mem_,
                           &scope_dump_mapped_);
  }

  // ---- SubmitCopy (XR thread), after HudCopy: the lens, or nothing ----
  VkCommandBuffer ScopeCopy(VkImage source, VkImage source_right, VkImage target, bool check, int record,
                            bool dl_inflight, const HeadPose& pose) {
    int type = -1, hand = -1;
    if (!scope_enabled_ || !ScopeWeapon(&type, &hand)) {
      if (scope_enabled_ && type >= 0 && quest_scope::SniperType(type)) ++scope_stats_.skip_weapon;
      return VK_NULL_HANDLE;
    }
    scope_last_weapon_ = type;
    scope_last_hand_ = hand;
    const int slot = quest_hud::HudCmdSlot(record, kHudCmds - 1);
    if (check || dl_inflight || slot < 0 || TheaterOn() || g3_mode_ != 0 || ring_width_ != swapchain_width_ ||
        ring_height_ != swapchain_height_) {
      ++scope_stats_.skip_gate;
      return VK_NULL_HANDLE;
    }
    if (!pose.valid || !(pose.render_tan_w > 0.0f) || !(pose.render_tan_h > 0.0f)) {
      ++scope_stats_.skip_pose;
      return VK_NULL_HANDLE;
    }
    namespace qs = quest_scope;
    State& s = S();
    qs::View v;
    v.tan_w = pose.render_tan_w;
    v.tan_h = pose.render_tan_h;
    v.width = ring_width_;
    v.height = ring_height_;
    {  // the eyes where the layer puts them (quest_xr.cpp Frame: LayerEyeOffsets of this pair's own tags)
      const quest_eye::LayerOffsets off = quest_eye::LayerEyeOffsets(
          EyeCenterMode(), s.stereo_ipd.load(std::memory_order_relaxed), pose.eye_shift, pose.frame_ipd);
      v.off[0] = off.off[0];
      v.off[1] = off.off[1];
    }
    for (int eye = 0; eye < 2; ++eye) {  // the shown window (the layer's rounding)
      v.win[eye] = {0, 0, int32_t(ring_width_), int32_t(ring_height_)};
      float window[4];
      if (EyeWindow(eye, window)) {
        const float sw = float(ring_width_), sh = float(ring_height_);
        const int32_t x0 = int32_t(std::floor(window[0] * sw)), y0 = int32_t(std::floor(window[1] * sh));
        const int32_t x1 = std::min(int32_t(std::ceil(window[2] * sw)), int32_t(ring_width_));
        const int32_t y1 = std::min(int32_t(std::ceil(window[3] * sh)), int32_t(ring_height_));
        if (x1 > x0 && y1 > y0) v.win[eye] = {x0, y0, x1 - x0, y1 - y0};
      }
    }
    qs::In in;
    for (int h = 0; h < 2; ++h) {
      in.hand_valid[h] = pose.hand_valid[h];
      in.hand_pos[h] = {pose.hand_position[h][0], pose.hand_position[h][1], pose.hand_position[h][2]};
      in.hand_rot[h] = {pose.hand_orientation[h][0], pose.hand_orientation[h][1], pose.hand_orientation[h][2],
                        pose.hand_orientation[h][3]};
    }
    in.hold = hand;
    in.support = hand == 1 && (SupportGripFlags() & kDriveGrabL) != 0;
    const int64_t now_ms = SteadyMs();
    {
      ScopeGun gun;
      bool own = false;
      const bool have = scope_fake_ <= 0 && ScopeGunOf(pose.serial, type, hand, &gun, &own);
      const int from = scope_fake_ > 0 ? int(qs::kGunGrip) : qs::StepGun(scope_gun_wait_, have, type, hand, now_ms);
      if (from == qs::kGunHide) {
        ++scope_stats_.gun_wait;
        scope_latch_ = qs::Latch{};
        return VK_NULL_HANDLE;
      }
      if (from == qs::kGunDrawn) {
        ++(own ? scope_stats_.gun_own : scope_stats_.gun_near);
        in.gun = true;
        in.gun_x = {gun.x[0], gun.x[1], gun.x[2]};
        in.gun_y = {gun.y[0], gun.y[1], gun.y[2]};
        in.gun_z = {gun.z[0], gun.z[1], gun.z[2]};
        in.gun_d = {gun.d[0], gun.d[1], gun.d[2]};
        scope_stats_.gun_mm = qs::Len(in.gun_d) * 1000.0;
        scope_stats_.gun_deg = qs::GunTurnDeg(in);
      } else {
        ++scope_stats_.gun_none;
      }
    }
    const double dt = double(now_ms - scope_latch_ms_) * 1e-3;
    if (!(dt >= 0.0 && dt < 0.3)) scope_latch_ = qs::Latch{};
    const bool was_aim = scope_latch_.aim, was_full = scope_latch_.full;
    const qs::Frame f = qs::ComputeFrame(in, scope_tuning_, v, &scope_latch_, dt < 0.3 ? std::max(dt, 0.0) : 0.0);
    scope_latch_ms_ = now_ms;
    scope_supported_ = f.bent;
    if (scope_latch_.aim) ++scope_stats_.aim;
    if (was_aim && !scope_latch_.aim) ++scope_stats_.aim_drops;
    if (was_full && !scope_latch_.full) ++scope_stats_.full_drops;
    if (!f.valid) {
      ++scope_stats_.skip_why[std::clamp(f.why, 0, int(qs::kWhyCount) - 1)];
      return VK_NULL_HANDLE;
    }
    if (!ScopeEnsure()) return VK_NULL_HANDLE;
    const qs::Copy copy = qs::PlanCopy(f, v);
    const bool dump = scope_dump_want_ && ScopeEnsureDump();
    qs::EyeDraw eyes[2], raw[2];
    for (int eye = 0; eye < 2; ++eye) {
      eyes[eye] = qs::PlanEye(f, scope_tuning_, v, eye, copy, false);
      if (dump) raw[eye] = qs::PlanEye(f, scope_tuning_, v, eye, copy, true);
    }
    VkImageView views[2] = {};
    for (int eye = 0; eye < 2; ++eye)
      if (eyes[eye].draw && !(views[eye] = ScopeTargetView(target, uint32_t(eye)))) eyes[eye].draw = false;
    if (!eyes[0].draw && !eyes[1].draw && !dump) return VK_NULL_HANDLE;
    // stats
    ++scope_stats_.frames;
    if (f.bent) ++scope_stats_.bent;
    if (f.source < 0) ++scope_stats_.no_source;
    if (copy.clamped) ++scope_stats_.clamped;
    ++scope_stats_.full_reason[std::clamp(f.full_reason, 0, 4)];
    for (int eye = 0; eye < 2; ++eye) {
      scope_stats_.last_axis_mm[eye] = f.eye_axis_m[eye] * 1000.0;
      scope_stats_.last_back_mm[eye] = f.eye_back_m[eye] * 1000.0;
      if (!eyes[eye].draw) continue;
      ++scope_stats_.eyes;
      if (eyes[eye].full) {
        ++scope_stats_.full_eyes;
        scope_stats_.last_full_fov = eyes[eye].full_fov_deg;
      }
      if (!eyes[eye].picture) ++scope_stats_.dark;
    }
    if (const qs::Sight sight = qs::SightOf(f, in, v); sight.ok && copy.valid) {  // the shot goes along this line
      const qs::Quat q{pose.orientation[0], pose.orientation[1], pose.orientation[2], pose.orientation[3]};
      const qs::V3 dir = qs::Rotate(q, sight.dir), eye = qs::Rotate(q, sight.eye_from_grip);
      std::lock_guard<std::mutex> lock(s.scope_sight_mutex);
      s.scope_sight = {{float(dir.x), float(dir.y), float(dir.z)}, {float(eye.x), float(eye.y), float(eye.z)}, hand};
      s.scope_sight_ms = now_ms;
    }
    scope_stats_.last_source = f.source;
    scope_stats_.last_full_eye = f.full_eye;
    scope_stats_.last_full_s = f.full_s;
    scope_stats_.last_copy_w = copy.w;
    scope_stats_.last_copy_h = copy.h;
    // GPU time of the previous submit of this slot (its record / fence_ was reaped before this copy)
    if (scope_ts_pool_ && scope_cmd_ts_[slot]) {
      uint64_t t[2] = {};
      if (XrTsDev().GetQueryPoolResults(s.device, scope_ts_pool_, uint32_t(2 * slot), 2, sizeof(t), t, sizeof(uint64_t),
                                        VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const uint32_t bits = XrTsDev().valid_bits;
        const uint64_t mask = bits >= 64 ? ~0ull : ((1ull << bits) - 1);
        qs::NoteGpu(scope_stats_, double((t[1] - t[0]) & mask) * XrTsDev().period_ns / 1000.0, scope_cmd_full_[slot]);
      }
      scope_cmd_ts_[slot] = false;
    }
    Device& d = s.vk;
    G3Fn& fn = G().fn;
    const VkCommandBuffer c = scope_cmds_[slot];
    d.ResetCommandBuffer(c, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(c, &begin);
    const auto barrier = [&](const VkImageMemoryBarrier& b, VkPipelineStageFlags from, VkPipelineStageFlags to) {
      d.CmdPipelineBarrier(c, from, to, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    constexpr VkPipelineStageFlags kT = VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr VkPipelineStageFlags kFs = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    constexpr VkPipelineStageFlags kCa = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (scope_ts_pool_) {
      XrTsDev().CmdResetQueryPool(c, scope_ts_pool_, uint32_t(2 * slot), 2);
      // (BOTTOM_OF_PIPE: written once the earlier work of this queue is done - the eye copy / HUD are not counted)
      XrTsDev().CmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, scope_ts_pool_, uint32_t(2 * slot));
    }
    // 1. the source eye's square -> the lens image (src stage FRAGMENT: the previous copy's lens draw may still sample it)
    if (copy.valid) {
      barrier(ImageBarrier(scope_lens_, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
              kFs | kT, kT);
      VkImageCopy region{};
      region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.srcOffset = {copy.x, copy.y, 0};
      region.extent = {copy.w, copy.h, 1};
      d.CmdCopyImage(c, copy.eye == 1 ? source_right : source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scope_lens_,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      barrier(ImageBarrier(scope_lens_, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
              kT, kFs | kT);
    } else {  // no picture: the shader never samples (flag 2 off); keep the layout the set names
      barrier(ImageBarrier(scope_lens_, 0, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
              kFs | kT, kFs);
    }
    // 2. the lens into each eye layer (the eye copy / HUD cover left the target in COLOR_ATTACHMENT_OPTIMAL)
    barrier(ImageBarrier(target, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2),
            kT | kCa, kCa);
    const auto draw_eye = [&](VkImageView view, VkPipeline pipe, const qs::EyeDraw& e) {
      VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      attachment.imageView = view;
      attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      const VkRect2D area{{e.area.x, e.area.y}, {uint32_t(e.area.w), uint32_t(e.area.h)}};
      rendering.renderArea = area;
      rendering.layerCount = 1;
      rendering.colorAttachmentCount = 1;
      rendering.pColorAttachments = &attachment;
      fn.CmdBeginRendering(c, &rendering);
      fn.CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
      fn.CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, scope_layout_, 0, 1, &scope_set_, 0, nullptr);
      const VkViewport viewport{0.0f, 0.0f, float(ring_width_), float(ring_height_), 0.0f, 1.0f};
      scope_set_viewport_(c, 0, 1, &viewport);
      scope_set_scissor_(c, 0, 1, &area);
      fn.CmdPushConstants(c, scope_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                          uint32_t(sizeof(qs::Push)), &e.push);
      fn.CmdDraw(c, 6, 1, 0, 0);
      fn.CmdEndRendering(c);
    };
    for (int eye = 0; eye < 2; ++eye)
      if (eyes[eye].draw) draw_eye(views[eye], scope_pipe_, eyes[eye]);
    barrier(ImageBarrier(target, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2),
            kCa, kCa);
    if (scope_ts_pool_) XrTsDev().CmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, scope_ts_pool_,
                                                    uint32_t(2 * slot + 1));
    // 3. (debug dump) the eye images + the lens drawn RAW into the private UNORM copy, read back with the lens image
    scope_dump_rec_ = dump;
    if (dump) {
      barrier(ImageBarrier(scope_dump_img_, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2),
              kT, kT);
      for (uint32_t eye = 0; eye < 2; ++eye) {
        VkImageCopy whole{};
        whole.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        whole.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye, 1};
        whole.extent = {ring_width_, ring_height_, 1};
        d.CmdCopyImage(c, eye == 1 ? source_right : source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scope_dump_img_,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
      }
      barrier(ImageBarrier(scope_dump_img_, VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2),
              kT, kCa);
      for (int eye = 0; eye < 2; ++eye)
        if (raw[eye].draw) draw_eye(scope_dump_views_[eye], scope_pipe_raw_, raw[eye]);
      barrier(ImageBarrier(scope_dump_img_, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2),
              kCa, kT);
      for (uint32_t eye = 0; eye < 2; ++eye) {
        VkBufferImageCopy readback{};
        readback.bufferOffset = VkDeviceSize(ring_width_) * ring_height_ * 4 * eye;
        readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye, 1};
        readback.imageExtent = {ring_width_, ring_height_, 1};
        d.CmdCopyImageToBuffer(c, scope_dump_img_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scope_dump_buf_, 1, &readback);
      }
      if (copy.valid) {
        barrier(ImageBarrier(scope_lens_, 0, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
                kFs | kCa, kT);
        VkBufferImageCopy lens{};
        lens.bufferOffset = VkDeviceSize(ring_width_) * ring_height_ * 4 * 2;
        lens.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        lens.imageExtent = {qs::kLensSize, qs::kLensSize, 1};
        d.CmdCopyImageToBuffer(c, scope_lens_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scope_dump_buf_, 1, &lens);
      }
      char t[900];
      std::snprintf(t, sizeof(t),
                    "weapon %d hand %d zoom %.1f full_on %d full_eye %d full_s %.3f full_tan_app %.4f full_tan_content "
                    "%.4f capped %d reason %d\nsource %d copy %d %d %u %u clamped %d tan_half %.5f radius_mm %.1f bent %d\n"
                    "centre %.4f %.4f %.4f axis %.4f %.4f %.4f up %.4f %.4f %.4f\neye_axis_mm %.1f %.1f eye_back_mm %.1f "
                    "%.1f off %.4f %.4f tan %.4f %.4f ring %u %u\narea L %d %d %d %d draw %d full %d pic %d | "
                    "R %d %d %d %d draw %d full %d pic %d\n",
                    type, hand, scope_tuning_.zoom, int(scope_tuning_.full_on), f.full_eye, f.full_s, f.full_tan_app,
                    f.full_tan_content, int(f.full_capped), f.full_reason, f.source, copy.x, copy.y, copy.w, copy.h,
                    int(copy.clamped), f.tan_half, f.radius * 1000.0, int(f.bent), f.centre.x, f.centre.y, f.centre.z,
                    f.axis.x, f.axis.y, f.axis.z, f.up.x, f.up.y, f.up.z, f.eye_axis_m[0] * 1000.0,
                    f.eye_axis_m[1] * 1000.0, f.eye_back_m[0] * 1000.0, f.eye_back_m[1] * 1000.0, v.off[0], v.off[1],
                    v.tan_w, v.tan_h, ring_width_, ring_height_, eyes[0].area.x, eyes[0].area.y, eyes[0].area.w,
                    eyes[0].area.h, int(eyes[0].draw), int(eyes[0].full), int(eyes[0].picture), eyes[1].area.x,
                    eyes[1].area.y, eyes[1].area.w, eyes[1].area.h, int(eyes[1].draw), int(eyes[1].full),
                    int(eyes[1].picture));
      scope_dump_text_ = t;
    }
    d.EndCommandBuffer(c);
    scope_cmd_ts_[slot] = scope_ts_pool_ != VK_NULL_HANDLE;
    scope_cmd_full_[slot] = (eyes[0].draw && eyes[0].full) || (eyes[1].draw && eyes[1].full);
    if (copy.valid) ++scope_stats_.copies;
    scope_pending_ = true;
    scope_pending_slot_ = slot;
    return c;
  }
  int scope_pending_slot_ = -1;

  // SubmitCopy, after its submit: a failed submit drops the slot's timestamps; a recorded dump waits its fence (bounded)
  void ScopeAfterSubmit(bool submitted, VkFence fence) {
    if (!scope_pending_) return;
    scope_pending_ = false;
    if (!submitted && scope_pending_slot_ >= 0) scope_cmd_ts_[scope_pending_slot_] = false;
    if (scope_dump_rec_) {
      scope_dump_rec_ = false;
      Device& d = S().vk;
      if (submitted && d.WaitForFences(S().device, 1, &fence, VK_TRUE, 200000000ull) == VK_SUCCESS) ScopeWriteDump();
    }
  }
  void ScopeWriteDump() {
    State& s = S();
    const std::string base = s.files_dir + "/xr_scope_" + std::to_string(scope_dumps_++);
    const auto* bytes = static_cast<const uint8_t*>(scope_dump_mapped_);
    const size_t eye_bytes = size_t(ring_width_) * ring_height_ * 4;
    HudWritePpm(base + "_L.ppm", reinterpret_cast<const uint32_t*>(bytes), ring_width_, ring_height_);
    HudWritePpm(base + "_R.ppm", reinterpret_cast<const uint32_t*>(bytes + eye_bytes), ring_width_, ring_height_);
    HudWritePpm(base + "_lens.ppm", reinterpret_cast<const uint32_t*>(bytes + 2 * eye_bytes), quest_scope::kLensSize,
                quest_scope::kLensSize);
    if (FILE* file = std::fopen((base + ".txt").c_str(), "w")) {
      std::fputs(scope_dump_text_.c_str(), file);
      std::fclose(file);
    }
    std::remove((s.files_dir + "/xr_scope_dump_request").c_str());
    scope_dump_want_ = false;
    QLOG(ANDROID_LOG_WARN, "XR scope: dump %s_L/_R/_lens.ppm written", base.c_str());
  }

  // Session end, after the device went idle.
  void ScopeDestroy() {
    State& s = S();
    Device& d = s.vk;
    if (G().fn_loaded && G().fn_ok) {
      G3Fn& f = G().fn;
      for (const ScopeView& v : scope_views_) f.DestroyImageView(s.device, v.view, nullptr);
      for (VkImageView& v : scope_dump_views_)
        if (v) f.DestroyImageView(s.device, v, nullptr);
      if (scope_pipe_) f.DestroyPipeline(s.device, scope_pipe_, nullptr);
      if (scope_pipe_raw_) f.DestroyPipeline(s.device, scope_pipe_raw_, nullptr);
      if (scope_layout_) f.DestroyPipelineLayout(s.device, scope_layout_, nullptr);
      if (scope_vs_) f.DestroyShaderModule(s.device, scope_vs_, nullptr);
      if (scope_fs_) f.DestroyShaderModule(s.device, scope_fs_, nullptr);
      if (scope_desc_pool_) f.DestroyDescriptorPool(s.device, scope_desc_pool_, nullptr);
      if (scope_set_layout_) f.DestroyDescriptorSetLayout(s.device, scope_set_layout_, nullptr);
      if (scope_lens_view_) f.DestroyImageView(s.device, scope_lens_view_, nullptr);
    }
    if (scope_sampler_ && scope_destroy_sampler_) scope_destroy_sampler_(s.device, scope_sampler_, nullptr);
    if (scope_ts_pool_) XrTsDev().DestroyQueryPool(s.device, scope_ts_pool_, nullptr);
    if (scope_lens_) d.DestroyImage(s.device, scope_lens_, nullptr);
    if (scope_lens_mem_) d.FreeMemory(s.device, scope_lens_mem_, nullptr);
    if (scope_dump_img_) d.DestroyImage(s.device, scope_dump_img_, nullptr);
    if (scope_dump_img_mem_) d.FreeMemory(s.device, scope_dump_img_mem_, nullptr);
    if (scope_dump_buf_) d.DestroyBuffer(s.device, scope_dump_buf_, nullptr);
    if (scope_dump_mem_) d.FreeMemory(s.device, scope_dump_mem_, nullptr);
    scope_views_.clear();
    scope_dump_views_[0] = scope_dump_views_[1] = VK_NULL_HANDLE;
    scope_pipe_ = scope_pipe_raw_ = VK_NULL_HANDLE;
    scope_layout_ = VK_NULL_HANDLE;
    scope_vs_ = scope_fs_ = VK_NULL_HANDLE;
    scope_desc_pool_ = VK_NULL_HANDLE;
    scope_set_layout_ = VK_NULL_HANDLE;
    scope_set_ = VK_NULL_HANDLE;
    scope_lens_view_ = VK_NULL_HANDLE;
    scope_sampler_ = VK_NULL_HANDLE;
    scope_ts_pool_ = VK_NULL_HANDLE;
    scope_lens_ = scope_dump_img_ = VK_NULL_HANDLE;
    scope_lens_mem_ = scope_dump_img_mem_ = scope_dump_mem_ = VK_NULL_HANDLE;
    scope_dump_buf_ = VK_NULL_HANDLE;
    scope_dump_mapped_ = nullptr;
    for (VkCommandBuffer& c : scope_cmds_) c = VK_NULL_HANDLE;  // (pool_ goes with the session)
    for (bool& b : scope_cmd_ts_) b = false;
    scope_built_ = scope_failed_ = scope_pending_ = scope_dump_rec_ = false;
  }
