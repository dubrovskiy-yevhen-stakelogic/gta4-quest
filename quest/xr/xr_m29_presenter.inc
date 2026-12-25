// The XR thread's part. Included by quest_xr.cpp inside class Presenter (private), after xr_g3_presenter.inc. Every
// function returns at once when its launch switch is off (M29L(), xr_m29.inc), so with all props unset no OpenXR /
// Vulkan call of this file runs. Hooks in Presenter (one line each): Create -> M29SessionCreated, Frame ->
// M29AfterWaitFrame / M29AfterImages / M29ChainViews / M29AfterEndFrame, SubmitCopy -> M29ColorCopy /
// M29ColorAfterSubmit (a6 only), PublishHead -> M29Publish (xr_m29.inc), Run's report -> M29Tail / M29Report, Destroy
// -> M29Destroy.
//
// AppSW probe (P0, debug.gta4.xr_appsw 1): one set (two with warpsets 2) of motion-vector (R16G16B16A16_SFLOAT,
// COLOR_ATTACHMENT | SAMPLED) and depth (first offered of D24S8 / X8D24 / D32F / D16 / D32FS8, DEPTH_STENCIL_ATTACHMENT
// | SAMPLED) swapchains at the runtime's recommended motion-vector rect: topo 0 one swapchain each with arraySize 2
// (sub-image = the eye window scaled), topo 1 / 2 one per eye with arraySize 1 (rect from 0; topo 2 also copies the
// colour eye windows into an SRGB swapchain per eye, arm a6). A frame with a new pair whose set was waited clears it
// (render pass, loadOp CLEAR: MV 0, depth 1.0) on the XR queue and releases it; every projection frame after the
// first release carries XrCompositionLayerSpaceWarpInfoFB on both views (identity delta, minDepth 0 maxDepth 1,
// nearZ 0.1 farZ 1000), FRAME_SKIP by M29Decide (xr_m29_logic.h). The next set is acquired + waited right after
// xrEndFrame (prefetch: at most kM29WaitNs per wait and kM29FrameWaitBudgetNs for all waits of the frame; a timeout is
// retried after the next xrEndFrame, the pair goes with the last set and the skip bit, reason "wait"). Nothing between
// xrBeginFrame and xrEndFrame blocks: the clear's previous fence and a6's colour images are only polled (not ready:
// that write / copy is skipped for the pair). A failure while setting up refuses the probe (log "appsw refused: ..."):
// no info is ever chained and the runtime stays at the full rate.

  static constexpr int64_t kM29WaitNs = 2000000;             // prefetch: one xrWaitSwapchainImage at most
  static constexpr int64_t kM29FrameWaitBudgetNs = 2000000;  // prefetch: all waits of one XR frame together

  struct M29Vk {
    PFN_vkCreateImageView CreateImageView = nullptr;
    PFN_vkDestroyImageView DestroyImageView = nullptr;
    PFN_vkCreateRenderPass CreateRenderPass = nullptr;
    PFN_vkDestroyRenderPass DestroyRenderPass = nullptr;
    PFN_vkCreateFramebuffer CreateFramebuffer = nullptr;
    PFN_vkDestroyFramebuffer DestroyFramebuffer = nullptr;
    PFN_vkCmdBeginRenderPass CmdBeginRenderPass = nullptr;
    PFN_vkCmdEndRenderPass CmdEndRenderPass = nullptr;
  };
  struct M29Sc {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
    uint32_t layers = 1;
    bool depth = false;
    std::vector<VkImageView> views;          // [image * layers + layer]
    std::vector<VkFramebuffer> framebuffers;  // same index
    M29ChainState chain;
  };
  struct M29Set {
    M29Sc mv[2], depth[2];  // [0] only with topo 0
  };
  struct M29Color {  // a6: the colour of one eye
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
    M29ChainState chain;
    M29Rect pending, shown;  // source window (x, y = offset in the frame; copied to 0)
    uint64_t pending_seq = 0, shown_seq = 0;  // copy sequence held (0 = none / failed)
  };

  M29Vk m29vk_;
  M29Set m29_sets_[2];
  bool m29_appsw_ = false;      // the probe is live (set up, not refused)
  bool m29_setup_done_ = false;
  uint32_t m29_mv_w_ = 0, m29_mv_h_ = 0;
  int64_t m29_depth_format_ = 0;
  VkRenderPass m29_rp_mv_ = VK_NULL_HANDLE, m29_rp_depth_ = VK_NULL_HANDLE;
  VkCommandPool m29_pool_ = VK_NULL_HANDLE;
  VkCommandBuffer m29_cmd_ = VK_NULL_HANDLE, m29_color_cmd_ = VK_NULL_HANDLE;
  VkFence m29_fence_ = VK_NULL_HANDLE;
  bool m29_fence_pending_ = false;
  uint64_t m29_written_ = 0;
  int m29_last_set_ = -1;  // the set released last (-1: none yet)
  XrCompositionLayerSpaceWarpInfoFB m29_info_[2] = {{XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB},
                                                    {XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB}};
  // vr-sw-live withdraw (xr_sw_live_logic.h InfoPlan, debug.gta4.xr_appsw_withdraw 1 KEEP): m29_info_ holds an info
  // that went out this session (its swapchains alive); XR frames that chained it again as a FRAME_SKIP hold.
  bool m29_info_valid_ = false;
  uint32_t m29_hold_frames_ = 0;
  // KEEP: the last info again on both views with FRAME_SKIP_BIT and an identity delta (the runtime's last released MV
  // / depth images; nothing new is written). false: nothing to hold (no info yet / the swapchains are gone).
  bool M29HoldInfo(XrCompositionLayerProjectionView views[2]) {
    if (!m29_info_valid_ || m29_last_set_ < 0) return false;
    for (int eye = 0; eye < 2; ++eye) {
      XrCompositionLayerSpaceWarpInfoFB& info = m29_info_[eye];
      info.next = nullptr;
      info.layerFlags = XR_COMPOSITION_LAYER_SPACE_WARP_INFO_FRAME_SKIP_BIT_FB;
      info.appSpaceDeltaPose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
      info.appSpaceDeltaPose.position = {0.0f, 0.0f, 0.0f};
      views[eye].next = &info;
    }
    ++m29_hold_frames_;
    return true;
  }
  M29Color m29_color_[2];
  bool m29_color_failed_ = false, m29_color_pending_ = false, m29_color_attempt_ = false;
  uint64_t m29_shared_seq_ = 0, m29_shared_shown_seq_ = 0;  // a6: shared copies issued / the one the shared swapchain shows
  M29WaitBudget m29_budget_;
  int m29_skip_mode_ = 1;
  int64_t m29_skip_read_ns_ = 0;
  // 5 s counters (XR present tail)
  uint32_t m29_info_frames_ = 0, m29_skip_[kM29SkipReasonCount] = {}, m29_repeat_ = 0,
           m29_new_pairs_ = 0, m29_noinfo_images_ = 0, m29_nochain_ = 0, m29_writes_ = 0, m29_write_fail_ = 0,
           m29_color_fail_ = 0, m29_endframe_fail_ = 0, m29_chained_this_frame_ = 0, m29_write_busy_ = 0,
           m29_color_skip_ = 0, m29_color_eye_frames_ = 0, m29_color_shared_frames_ = 0;
  bool m29_chain_skip_ = false;  // POSECHECK: this frame's space-warp info carries FRAME_SKIP
  XrResult m29_last_endframe_ = XR_SUCCESS;
  M29Window m29_wait_us_;          // prefetch xrWaitSwapchainImage durations of the MV / depth sets (us)
  M29Window m29_wait_color_us_;    // a6: the same for the colour swapchains per eye (us; separate)
  M29Window m29_wait_interval_;    // xrWaitFrame return to return (ms)
  M29Window m29_wait_pdt_;         // PDT - xrWaitFrame return (ms)
  int64_t m29_t_wait_ = 0, m29_prev_wait_ = 0, m29_offset_ns_ = 0;
  uint32_t m29_last_latched_ = 0;
  // perf metrics
  PFN_xrQueryPerformanceMetricsCounterMETA m29_perf_query_ = nullptr;
  XrPath m29_perf_path_[kM29PerfCount] = {};
  bool m29_perf_listed_[kM29PerfCount] = {};
  bool m29_perf_on_ = false;
  int64_t m29_perf_next_ns_ = 0;
  M29Window m29_perf_win_[kM29PerfCount];
  double m29_perf_last_[kM29PerfCount] = {};
  int m29_perf_unit_[kM29PerfCount] = {};
  uint32_t m29_perf_invalid_[kM29PerfCount] = {}, m29_perf_polls_ = 0;

  // ---- setup (Create, after the session) ----
  void M29SessionCreated() {
    const M29Launch& l = M29L();
    if (!l.Any()) return;
    State& s = S();
    // M0: the display refresh rates (XR_FB_display_refresh_rate is enabled today; the calls are new).
    if (s.refresh_rate) {
      PFN_xrEnumerateDisplayRefreshRatesFB enumerate = nullptr;
      PFN_xrGetDisplayRefreshRateFB current = nullptr;
      if (XrLoad("xrEnumerateDisplayRefreshRatesFB", enumerate) && XrLoad("xrGetDisplayRefreshRateFB", current)) {
        uint32_t count = 0;
        float rates[16] = {};
        float now = 0.0f;
        const XrResult r1 = enumerate(session_, 16, &count, rates);
        const XrResult r2 = current(session_, &now);
        char text[300];
        M29FormatRates(text, sizeof(text), rates, XR_SUCCEEDED(r1) ? std::min<uint32_t>(count, 16) : 0, now);
        QLOG(ANDROID_LOG_WARN, "m29 refresh %s [enumerate %d, get %d]", text, int(r1), int(r2));
      }
    } else {
      QLOG(ANDROID_LOG_WARN, "m29 refresh: XR_FB_display_refresh_rate not enabled (no list)");
    }
    if (l.perf) M29PerfSetup();
    if (l.appsw.mode) {
      m29_skip_mode_ = l.appsw.skip;
      if (!M29AppswSetup()) {
        M29AppswRefuse("setup");
      } else if (l.appsw.mode == 2) {
        AppswP2Setup();  // xr_appsw_presenter.inc: refused -> this mode-1 probe stays
      }
    }
  }

  // Optional subsecond diagnostics. A change is observed at a wake, not
  // necessarily caused by the immediately preceding submission.
  bool m29_drop_trace_ = false;
  double m29_drop_prev_ = -1;
  void M29TraceDrops(int64_t wake, XrTime pdt) {
    XrPerformanceMetricsCounterMETA val{XR_TYPE_PERFORMANCE_METRICS_COUNTER_META};
    double n = 0;
    if (XR_FAILED(m29_perf_query_(session_, m29_perf_path_[kM29PerfDropped], &val)) ||
        !M29PerfDecode(uint64_t(val.counterFlags), val.floatValue, val.uintValue, &n)) {
      m29_drop_trace_ = false;
      QLOG(ANDROID_LOG_WARN, "XR drop trace unavailable");
      return;
    }
    if (n != m29_drop_prev_) {
      QLOG(ANDROID_LOG_WARN, "XR drop wake %lld pdt %lld count %.0f delta %.0f",
           (long long)wake, (long long)pdt, n, m29_drop_prev_ < 0 ? 0.0 : n - m29_drop_prev_);
      m29_drop_prev_ = n;
    }
  }

  void M29PerfSetup() {
    State& s = S();
    Xr& x = X();
    PFN_xrEnumeratePerformanceMetricsCounterPathsMETA enumerate = nullptr;
    PFN_xrSetPerformanceMetricsStateMETA set_state = nullptr;
    if (!XrLoad("xrEnumeratePerformanceMetricsCounterPathsMETA", enumerate) ||
        !XrLoad("xrSetPerformanceMetricsStateMETA", set_state) ||
        !XrLoad("xrQueryPerformanceMetricsCounterMETA", m29_perf_query_)) {
      QLOG(ANDROID_LOG_ERROR, "perf: functions missing; off");
      return;
    }
    uint32_t count = 0;
    std::vector<XrPath> listed;
    if (XR_SUCCEEDED(enumerate(s.instance, 0, &count, nullptr)) && count && count <= 512) {
      listed.resize(count);
      if (XR_FAILED(enumerate(s.instance, count, &count, listed.data()))) listed.clear();
      listed.resize(std::min<size_t>(listed.size(), count));
    }
    std::string missing;
    uint32_t found = 0;
    for (int c = 0; c < kM29PerfCount; ++c) {
      m29_perf_path_[c] = XR_NULL_PATH;
      if (XR_FAILED(x.StringToPath(s.instance, M29PerfPath(c), &m29_perf_path_[c]))) continue;
      m29_perf_listed_[c] = std::find(listed.begin(), listed.end(), m29_perf_path_[c]) != listed.end();
      if (m29_perf_listed_[c]) {
        ++found;
      } else {
        missing += std::string(" ") + M29PerfKey(c);
      }
    }
    XrPerformanceMetricsStateMETA state{XR_TYPE_PERFORMANCE_METRICS_STATE_META};
    state.enabled = XR_TRUE;
    const XrResult r = set_state(session_, &state);
    m29_perf_on_ = XR_SUCCEEDED(r) && found > 0;
    char trace[PROP_VALUE_MAX] = {};
    m29_drop_prev_ = -1;
    m29_drop_trace_ = m29_perf_on_ && m29_perf_listed_[kM29PerfDropped] &&
        __system_property_get("debug.gta4.xr_drop_trace", trace) == 1 && trace[0] == '1';
    QLOG(m29_perf_on_ ? ANDROID_LOG_WARN : ANDROID_LOG_ERROR,
         "perf: XR_META_performance_metrics state %d, %u counters listed by the runtime, %u/%d wanted found%s%s; %s",
         int(r), uint32_t(listed.size()), found, int(kM29PerfCount), missing.empty() ? "" : ", missing:",
         missing.c_str(), m29_perf_on_ ? "polled at 1 Hz" : "off");
  }

  void M29AppswRefuse(const char* why) {
    QLOG(ANDROID_LOG_ERROR, "appsw refused: %s; no SpaceWarpInfo is chained (the runtime keeps the full rate)", why);
    m29_appsw_ = false;
    M29DestroyAppsw();
  }

  bool M29CreateSc(M29Sc& sc, int64_t format, bool depth, uint32_t width, uint32_t height, uint32_t layers) {
    State& s = S();
    Xr& x = X();
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = (depth ? XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) |
                      XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                      (AppswL().on && AppswL().cfg.dumpxr ? XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT : 0);  // P2 dumpxr
    info.format = format;
    info.sampleCount = 1;
    info.width = width;
    info.height = height;
    info.faceCount = 1;
    info.arraySize = layers;
    info.mipCount = 1;
    const XrResult r = x.CreateSwapchain(session_, &info, &sc.swapchain);
    if (XR_FAILED(r)) {
      QLOG(ANDROID_LOG_ERROR, "appsw: xrCreateSwapchain (%s, format %lld, %ux%u x%u) failed: %d", depth ? "depth" : "mv",
           (long long)format, width, height, layers, int(r));
      sc.swapchain = XR_NULL_HANDLE;
      return false;
    }
    uint32_t count = 0;
    x.EnumerateSwapchainImages(sc.swapchain, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    x.EnumerateSwapchainImages(sc.swapchain, count, &count,
                               reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    sc.images.clear();
    for (const auto& image : images) sc.images.push_back(image.image);
    sc.layers = layers;
    sc.depth = depth;
    sc.chain = M29ChainState{};
    // views + framebuffers per (image, layer)
    VkImageAspectFlags aspect = depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
    if (depth && M29DepthHasStencil(format)) aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
    for (VkImage image : sc.images) {
      for (uint32_t layer = 0; layer < layers; ++layer) {
        VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view_info.image = image;
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = VkFormat(format);
        view_info.subresourceRange = {aspect, 0, 1, layer, 1};
        VkImageView view = VK_NULL_HANDLE;
        if (m29vk_.CreateImageView(s.device, &view_info, nullptr, &view) != VK_SUCCESS) return false;
        sc.views.push_back(view);
        VkFramebufferCreateInfo fb_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb_info.renderPass = depth ? m29_rp_depth_ : m29_rp_mv_;
        fb_info.attachmentCount = 1;
        fb_info.pAttachments = &view;
        fb_info.width = width;
        fb_info.height = height;
        fb_info.layers = 1;
        VkFramebuffer fb = VK_NULL_HANDLE;
        if (m29vk_.CreateFramebuffer(s.device, &fb_info, nullptr, &fb) != VK_SUCCESS) return false;
        sc.framebuffers.push_back(fb);
      }
    }
    return !sc.images.empty();
  }

  VkRenderPass M29RenderPass(VkFormat format, bool depth) {
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const bool stencil = depth && M29DepthHasStencil(int64_t(format));
    a.stencilLoadOp = stencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = stencil ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                       : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    if (depth) {
      sub.pDepthStencilAttachment = &ref;
    } else {
      sub.colorAttachmentCount = 1;
      sub.pColorAttachments = &ref;
    }
    const VkPipelineStageFlags stages =
        depth ? VkPipelineStageFlags(VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT)
              : VkPipelineStageFlags(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = stages;
    dep.dstStageMask = stages;
    dep.srcAccessMask = 0;
    dep.dstAccessMask = depth ? VkAccessFlags(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)
                              : VkAccessFlags(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &a;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    if (m29vk_.CreateRenderPass(S().device, &info, nullptr, &pass) != VK_SUCCESS) return VK_NULL_HANDLE;
    return pass;
  }

  bool M29AppswSetup() {
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    const M29Launch& l = M29L();
    // The recommended motion-vector rect (XrSystemSpaceWarpPropertiesFB in xrGetSystemProperties).
    PFN_xrGetSystemProperties get_properties = nullptr;
    if (!XrLoad("xrGetSystemProperties", get_properties)) return false;
    XrSystemSpaceWarpPropertiesFB warp{XR_TYPE_SYSTEM_SPACE_WARP_PROPERTIES_FB};
    XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
    properties.next = &warp;
    const XrResult pr = get_properties(s.instance, s.system, &properties);
    m29_mv_w_ = warp.recommendedMotionVectorImageRectWidth;
    m29_mv_h_ = warp.recommendedMotionVectorImageRectHeight;
    QLOG(ANDROID_LOG_WARN, "appsw rect %ux%u (xrGetSystemProperties %d)", m29_mv_w_, m29_mv_h_, int(pr));
    if (XR_FAILED(pr) || m29_mv_w_ == 0 || m29_mv_h_ == 0 || m29_mv_w_ > 8192 || m29_mv_h_ > 8192) return false;
    // Formats.
    uint32_t count = 0;
    x.EnumerateSwapchainFormats(session_, 0, &count, nullptr);
    std::vector<int64_t> formats(count);
    x.EnumerateSwapchainFormats(session_, count, &count, formats.data());
    formats.resize(count);
    if (!M29Offered(formats.data(), formats.size(), kM29FmtRgba16F)) {
      QLOG(ANDROID_LOG_ERROR, "appsw: R16G16B16A16_SFLOAT swapchains not offered");
      return false;
    }
    m29_depth_format_ = M29PickDepthFormat(formats.data(), formats.size());
    if (!m29_depth_format_) {
      QLOG(ANDROID_LOG_ERROR, "appsw: no depth swapchain format offered");
      return false;
    }
    // Vulkan objects.
    const auto load = [&](const char* name, auto& out) {
      out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(d.gdpa(s.device, name));
      return out != nullptr;
    };
    if (!load("vkCreateImageView", m29vk_.CreateImageView) || !load("vkDestroyImageView", m29vk_.DestroyImageView) ||
        !load("vkCreateRenderPass", m29vk_.CreateRenderPass) || !load("vkDestroyRenderPass", m29vk_.DestroyRenderPass) ||
        !load("vkCreateFramebuffer", m29vk_.CreateFramebuffer) ||
        !load("vkDestroyFramebuffer", m29vk_.DestroyFramebuffer) ||
        !load("vkCmdBeginRenderPass", m29vk_.CmdBeginRenderPass) ||
        !load("vkCmdEndRenderPass", m29vk_.CmdEndRenderPass)) {
      QLOG(ANDROID_LOG_ERROR, "appsw: Vulkan render pass functions missing");
      return false;
    }
    m29_rp_mv_ = M29RenderPass(VK_FORMAT_R16G16B16A16_SFLOAT, false);
    m29_rp_depth_ = M29RenderPass(VkFormat(m29_depth_format_), true);
    if (!m29_rp_mv_ || !m29_rp_depth_) return false;
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = s.family;
    if (d.CreateCommandPool(s.device, &pool_info, nullptr, &m29_pool_) != VK_SUCCESS) return false;
    VkCommandBuffer buffers[2] = {};
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = m29_pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 2;
    if (d.AllocateCommandBuffers(s.device, &command_info, buffers) != VK_SUCCESS) return false;
    m29_cmd_ = buffers[0];
    m29_color_cmd_ = buffers[1];
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (d.CreateFence(s.device, &fence_info, nullptr, &m29_fence_) != VK_SUCCESS) return false;
    // Swapchains: topo 0 one (arraySize 2) per kind, topo 1 / 2 one per eye; warpsets sets.
    const int per_kind = l.appsw.topo == 0 ? 1 : 2;
    const uint32_t layers = l.appsw.topo == 0 ? 2 : 1;
    for (int set = 0; set < l.appsw.warpsets; ++set) {
      for (int i = 0; i < per_kind; ++i) {
        if (!M29CreateSc(m29_sets_[set].mv[i], kM29FmtRgba16F, false, m29_mv_w_, m29_mv_h_, layers)) return false;
        if (!M29CreateSc(m29_sets_[set].depth[i], m29_depth_format_, true, m29_mv_w_, m29_mv_h_, layers))
          return false;
      }
    }
    m29_appsw_ = true;
    m29_setup_done_ = true;
    QLOG(ANDROID_LOG_WARN,
         "appsw probe on: arm %s, mv %ux%u RGBA16F + depth format %lld, %d set(s) x %d swapchain(s) per kind, "
         "arraySize %u, %zu images each, skip %d (zero MV, depth 1.0 forward, near 0.1 far 1000, identity delta)",
         M29ArmName(l.appsw, g3_mode_, l.g3_targets), m29_mv_w_, m29_mv_h_, (long long)m29_depth_format_,
         l.appsw.warpsets, per_kind, layers, m29_sets_[0].mv[0].images.size(), l.appsw.skip);
    return true;
  }

  // ---- per frame ----

  // Frame, right after a successful xrWaitFrame.
  void M29AfterWaitFrame(const XrFrameState& fs) {
    const M29Launch& l = M29L();
    if (!l.Any()) return;
    const int64_t now = M29MonoNs();
    m29_t_wait_ = now;
    if (m29_drop_trace_) [[unlikely]] M29TraceDrops(now, fs.predictedDisplayTime);
    if (l.stages) {
      // XrTime -> CLOCK_MONOTONIC offset of this frame (identity without the extension).
      if (M29PfnConvertTimeToTimespec convert = M29Convert()) {
        timespec ts{};
        if (XR_SUCCEEDED(convert(S().instance, fs.predictedDisplayTime, &ts)))
          m29_offset_ns_ = (int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec) - int64_t(fs.predictedDisplayTime);
      }
      m29_wait_pdt_.Add(double(int64_t(fs.predictedDisplayTime) + m29_offset_ns_ - now) * 1e-6);
    }
    if (m29_prev_wait_) m29_wait_interval_.Add(double(now - m29_prev_wait_) * 1e-6);
    m29_prev_wait_ = now;
    m29_chained_this_frame_ = 0;
    m29_chain_skip_ = false;  // POSECHECK
  }

  // Frame, after the image decision (copy path or G3): the first show of a pose and the repeat count (P0).
  void M29AfterImages(bool new_image, const XrFrameState& fs, int64_t cm326_shown_ns) {
    const M29Launch& l = M29L();
    if (!l.Any()) return;
    if (l.stages && new_image && shown_pose_.valid && shown_pose_.serial && shown_pose_.serial != m29_last_latched_) {
      m29_last_latched_ = shown_pose_.serial;
      double chain_ms = -1.0;  // Auto A (xr_pace_presenter.inc; nothing unless debug.gta4.pace >= 1)
      double submit_ms = -1.0;  // The submit-chain A (xr_dl_presenter.inc; prop set only)
      const int64_t latch_ns = M29MonoNs();
      int64_t locate_ns = 0;
      M29Latch(shown_pose_.serial, latch_ns, int64_t(fs.predictedDisplayTime) + m29_offset_ns_, &chain_ms,
               dl_launch_ ? &submit_ms : nullptr, dl_launch_ && cm326_mode_ ? &locate_ns : nullptr);
      if (chain_ms > 0.0) PaceChainSample(chain_ms);
      if (submit_ms > 0.0) [[unlikely]] {
        const double sample = cm326_mode_ ? Cm326Pick(submit_ms, locate_ns, cm326_shown_ns, latch_ns) : submit_ms;
        if (sample > 0.0) DlChainSample(sample);
      }
    }
    if (l.appsw.mode) {
      if (new_image) {
        ++m29_new_pairs_;
      } else {
        ++m29_repeat_;
      }
    }
  }

  // Records + submits the clear of the waited set `set` and releases its images. false: nothing written.
  bool M29WriteSet(int set) {
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    M29Set& st = m29_sets_[set];
    const int per_kind = M29L().appsw.topo == 0 ? 1 : 2;
    if (m29_fence_pending_) {  // the previous clear (a frame ago): polled, never waited inside the frame
      if (d.GetFenceStatus(s.device, m29_fence_) != VK_SUCCESS) {
        ++m29_write_busy_;
        return false;
      }
      m29_fence_pending_ = false;
    }
    d.ResetCommandBuffer(m29_cmd_, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(m29_cmd_, &begin);
    for (int kind = 0; kind < 2; ++kind) {
      for (int i = 0; i < per_kind; ++i) {
        M29Sc& sc = kind == 0 ? st.mv[i] : st.depth[i];
        VkClearValue clear{};
        if (sc.depth) {
          clear.depthStencil = {1.0f, 0};
        } else {
          clear.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
        }
        for (uint32_t layer = 0; layer < sc.layers; ++layer) {
          VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
          rp.renderPass = sc.depth ? m29_rp_depth_ : m29_rp_mv_;
          rp.framebuffer = sc.framebuffers[size_t(sc.chain.index) * sc.layers + layer];
          rp.renderArea = {{0, 0}, {m29_mv_w_, m29_mv_h_}};
          rp.clearValueCount = 1;
          rp.pClearValues = &clear;
          m29vk_.CmdBeginRenderPass(m29_cmd_, &rp, VK_SUBPASS_CONTENTS_INLINE);
          m29vk_.CmdEndRenderPass(m29_cmd_);
        }
      }
    }
    d.EndCommandBuffer(m29_cmd_);
    d.ResetFences(s.device, 1, &m29_fence_);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &m29_cmd_;
    const VkResult r = d.QueueSubmit(s.xr_queue, 1, &submit, m29_fence_);
    m29_fence_pending_ = r == VK_SUCCESS;
    // Release (also after a failed submit: a waited image must go back; the probe is refused below).
    for (int kind = 0; kind < 2; ++kind) {
      for (int i = 0; i < per_kind; ++i) {
        M29Sc& sc = kind == 0 ? st.mv[i] : st.depth[i];
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (sc.chain.Release()) x.ReleaseSwapchainImage(sc.swapchain, &release);
      }
    }
    if (r != VK_SUCCESS) {
      ++m29_write_fail_;
      QLOG(ANDROID_LOG_ERROR, "appsw: clear submit failed: %d", int(r));
      return false;
    }
    ++m29_writes_;
    return true;
  }

  bool M29SetReady(int set) const {
    const M29Set& st = m29_sets_[set];
    const int per_kind = M29L().appsw.topo == 0 ? 1 : 2;
    for (int i = 0; i < per_kind; ++i)
      if (!st.mv[i].chain.Ready() || !st.depth[i].chain.Ready()) return false;
    return true;
  }

  // Frame, projection branch, after the views are built (before the layer goes into the list): a6's colour per eye,
  // the write of a new pair, the SpaceWarpInfo chain on both views.
  void M29ChainViews(XrCompositionLayerProjectionView views[2], bool new_image) {
    if (!m29_appsw_) return;
    if (!sw_gate_) [[unlikely]] {  // vr-sw-live: the SPACEWARP row is OFF - nothing written, nothing chained
      a_have_dec_ = false;
      a_wrote_frame_ = false;
      if (quest_swl::InfoPlan(a_withdraw_, false, m29_info_valid_) == quest_swl::kInfoHold && M29HoldInfo(views) &&
          a_win_mode_ != kAppswWinOff && appsw_p2_) [[unlikely]]
        AppswWinCheckChain(true);  // APPSW_WIN: this hold reads the last released images too
      return;
    }
    if (AppswP2ChainViews(views, new_image)) return;  // mode 2 live; else the probe below
    const M29Launch& l = M29L();
    const int set = M29NextSet(m29_written_, l.appsw.warpsets);
    const M29FrameDecision dec =
        M29Decide(m29_skip_mode_, new_image, M29SetReady(set), m29_last_set_ >= 0, menu::Visible());
    if (dec.write) {
      if (M29WriteSet(set)) {
        m29_last_set_ = set;
        ++m29_written_;
      } else if (m29_write_fail_ >= 3) {
        M29AppswRefuse("clear submits failing");
        return;
      }
    }
    // (after the write: a refusal above destroys the a6 colour swapchains, the views must not name them)
    // a6: the colour per eye from 0, only when both eye swapchains hold the copy of the image the shared swapchain
    // shows now (a pair whose eye copy was skipped goes with the shared swapchain, whose pose / rect / fov Frame
    // built); until the first eye copy the shared swapchain too.
    const bool eye_color = l.appsw.topo == 2 && !m29_color_failed_ &&
                           M29UseEyeColor(m29_color_[0].shown_seq, m29_color_[1].shown_seq, m29_shared_shown_seq_) &&
                           shown_pose_.render_tan_w > 0.0f && shown_pose_.render_tan_h > 0.0f;
    if (l.appsw.topo == 2) ++(eye_color ? m29_color_eye_frames_ : m29_color_shared_frames_);
    if (eye_color) {
      const float sw = float(swapchain_width_), sh = float(swapchain_height_);
      const float tw = shown_pose_.render_tan_w, th = shown_pose_.render_tan_h;
      for (int eye = 0; eye < 2; ++eye) {
        const M29Rect& r = m29_color_[eye].shown;
        views[eye].subImage.swapchain = m29_color_[eye].swapchain;
        views[eye].subImage.imageArrayIndex = 0;
        views[eye].subImage.imageRect = {{0, 0}, {r.w, r.h}};
        views[eye].fov.angleLeft = std::atan(-tw + 2.0f * tw * float(r.x) / sw);
        views[eye].fov.angleRight = std::atan(-tw + 2.0f * tw * float(r.x + r.w) / sw);
        views[eye].fov.angleUp = std::atan(th - 2.0f * th * float(r.y) / sh);
        views[eye].fov.angleDown = std::atan(th - 2.0f * th * float(r.y + r.h) / sh);
      }
    }
    if (m29_last_set_ < 0) {
      ++m29_noinfo_images_;
      return;
    }
    const M29Set& st = m29_sets_[m29_last_set_];
    for (int eye = 0; eye < 2; ++eye) {
      XrCompositionLayerSpaceWarpInfoFB& info = m29_info_[eye];
      info = XrCompositionLayerSpaceWarpInfoFB{XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB};
      info.layerFlags = dec.skip_bit ? XR_COMPOSITION_LAYER_SPACE_WARP_INFO_FRAME_SKIP_BIT_FB : 0;
      const int index = l.appsw.topo == 0 ? 0 : eye;
      const uint32_t layer = l.appsw.topo == 0 ? uint32_t(eye) : 0u;
      const XrRect2Di& c = views[eye].subImage.imageRect;
      const M29Rect color{c.offset.x, c.offset.y, c.extent.width, c.extent.height};
      const M29Rect mv = M29MvRect(l.appsw.topo, color, swapchain_width_, swapchain_height_, m29_mv_w_, m29_mv_h_);
      info.motionVectorSubImage.swapchain = st.mv[index].swapchain;
      info.motionVectorSubImage.imageArrayIndex = layer;
      info.motionVectorSubImage.imageRect = {{mv.x, mv.y}, {mv.w, mv.h}};
      info.depthSubImage.swapchain = st.depth[index].swapchain;
      info.depthSubImage.imageArrayIndex = layer;
      info.depthSubImage.imageRect = info.motionVectorSubImage.imageRect;
      info.appSpaceDeltaPose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
      info.appSpaceDeltaPose.position = {0.0f, 0.0f, 0.0f};
      info.minDepth = 0.0f;
      info.maxDepth = 1.0f;
      info.nearZ = 0.1f;
      info.farZ = 1000.0f;
      views[eye].next = &info;
    }
    ++m29_info_frames_;
    m29_chained_this_frame_ = 1;
    m29_info_valid_ = true;
    if (dec.skip_bit) ++m29_skip_[dec.reason];
  }

  // Frame, after xrEndFrame: errors, the prefetch of the next set, the skip prop (1 Hz), the META poll (1 Hz).
  void M29AfterEndFrame(XrResult r) {
    const M29Launch& l = M29L();
    if (!l.Any()) return;
    const int64_t now = M29MonoNs();
    if (m29_appsw_) {
      if (XR_FAILED(r)) {
        ++m29_endframe_fail_;
        m29_last_endframe_ = r;
      }
      if (!m29_chained_this_frame_) ++m29_nochain_;  // no projection layer (quad / nothing shown) or no set released yet
      AppswP2AfterEndFrame();  // Recorder / XR GPU trips, the pass's timestamps (nothing unless live)
      // one budget for every wait of this frame (MV / depth first, then a6's colour).
      // D3 mode 2 (debug.gta4.xr_prefetch 2): the MV / depth waits on what is left of the colour prefetch's deadline
      // (clamp(wake + interval - 2 ms, 1..20 ms) from its start) instead of their own 2 ms. A colour wait that used the
      // whole deadline (a timeout) leaves the MV / depth only polls (timeout 0) this frame: by design, no wait of this
      // frame reaches the next wake; an unwaited MV / depth image stays acquired and is waited again later, as today
      // after a 2 ms timeout.
      // Mode 1 frames whose colour prefetch waited: today's 2 ms, but ending no later than the next wake
      // - 2 ms (quest_xrpf::MvBudgetEnd; past it: polls), so the MV / depth after the colour wait cannot reach the wake.
      if (pf_mv_frame_) [[unlikely]] {
        m29_budget_.end_ns = pf_deadline_ns_;
      } else if (pf_mv_wake_ns_ > 0) [[unlikely]] {
        m29_budget_.end_ns = quest_xrpf::MvBudgetEnd(now, kM29FrameWaitBudgetNs, pf_mv_wake_ns_);
      } else {
        m29_budget_.Start(now, kM29FrameWaitBudgetNs);
      }
      if (sw_gate_) M29Prefetch(m29_sets_[M29NextSet(m29_written_, l.appsw.warpsets)]);  // (vr-sw-live: OFF none)
      if (sw_gate_ && l.appsw.topo == 2 && !m29_color_failed_) {
        for (M29Color& c : m29_color_)
          if (c.swapchain != XR_NULL_HANDLE) M29PrefetchOne(c.swapchain, c.chain, -1, m29_wait_color_us_);
      }
      if (pf_mv_frame_) [[unlikely]] PfMvDone();  // D3 mode 2: the block sample, flag cleared
      pf_mv_wake_ns_ = 0;  // (D3 mode 1: this frame's cap used)
      if (now >= m29_skip_read_ns_) {
        m29_skip_read_ns_ = now + 1000000000;
        char text[PROP_VALUE_MAX] = {};
        int mode = AppswP2SkipDefault(l.appsw.skip);  // 1 after a P2 fallback (l.appsw.skip otherwise)
        if (__system_property_get("debug.gta4.xr_appsw_skip", text) > 0) {
          const long v = std::strtol(text, nullptr, 10);
          mode = AppswSkipReread(v, appsw_p2_);  // 0 / 2 as given, else 1; P2: 3 (strict) only while P2 is live
        }
        if (mode != m29_skip_mode_) QLOG(ANDROID_LOG_WARN, "appsw skip %d (was %d)", mode, m29_skip_mode_);
        m29_skip_mode_ = mode;
      }
    }
    if (m29_perf_on_ && now >= m29_perf_next_ns_) {
      m29_perf_next_ns_ = now + 1000000000;
      M29PerfPoll();
    }
  }

  // Acquire (when none is held) + wait. timeout_ns < 0: from the frame's budget (m29_budget_, after xrEndFrame);
  // >= 0: that timeout (0 = poll).
  void M29PrefetchOne(XrSwapchain swapchain, M29ChainState& chain, int64_t timeout_ns, M29Window& stat) {
    Xr& x = X();
    if (chain.NextCall() == 1) {
      uint32_t index = 0;
      XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      chain.Acquired(XR_SUCCEEDED(x.AcquireSwapchainImage(swapchain, &acquire, &index)), index);
    }
    if (chain.NextCall() == 2) {
      const int64_t t0 = M29MonoNs();
      XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      // (D3 mode 2: no 2 ms cap per wait, only the shared deadline; `cut` then counts against 20 ms)
      wait.timeout = timeout_ns >= 0 ? timeout_ns
                                     : m29_budget_.Timeout(t0, pf_mv_frame_ ? quest_xrpf::kBudgetMaxNs : kM29WaitNs);
      const XrResult waited = x.WaitSwapchainImage(swapchain, &wait);
      stat.Add(double(M29MonoNs() - t0) * 1e-3);
      chain.Waited(waited == XR_SUCCESS);  // XR_TIMEOUT_EXPIRED: still acquired, waited again later
    }
  }
  void M29Prefetch(M29Set& set) {
    const int per_kind = M29L().appsw.topo == 0 ? 1 : 2;
    for (int i = 0; i < per_kind; ++i) {
      M29PrefetchOne(set.mv[i].swapchain, set.mv[i].chain, -1, m29_wait_us_);
      M29PrefetchOne(set.depth[i].swapchain, set.depth[i].chain, -1, m29_wait_us_);
    }
  }

  void M29PerfPoll() {
    ++m29_perf_polls_;
    for (int c = 0; c < kM29PerfCount; ++c) {
      if (!m29_perf_listed_[c]) continue;
      XrPerformanceMetricsCounterMETA value{XR_TYPE_PERFORMANCE_METRICS_COUNTER_META};
      double v = 0.0;
      if (XR_FAILED(m29_perf_query_(session_, m29_perf_path_[c], &value)) ||
          !M29PerfDecode(uint64_t(value.counterFlags), value.floatValue, value.uintValue, &v)) {
        ++m29_perf_invalid_[c];
        continue;
      }
      m29_perf_win_[c].Add(v);
      m29_perf_last_[c] = v;
      m29_perf_unit_[c] = int(value.counterUnit);
    }
  }

  // ---- a6: the colour eye windows into a swapchain per eye (SubmitCopy, XR thread, fence_ signalled) ----
  // Called for every shared copy SubmitCopy submits; nothing in it blocks (the eye images are polled; not ready =
  // this pair's eye copy is skipped and the layer shows the shared swapchain).
  VkCommandBuffer M29ColorCopy(VkImage source, VkImage source_right) {
    if (!m29_appsw_ || M29L().appsw.topo != 2 || g3_mode_ != 0 || m29_color_failed_) return VK_NULL_HANDLE;
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    if (m29_color_[0].swapchain == XR_NULL_HANDLE) {
      // the eye window is rounded in swapchain pixels (as Frame does) and copied from the ring image at the same
      // coordinates: both must be the same size (RecordCopy assumes it too).
      if (ring_width_ != swapchain_width_ || ring_height_ != swapchain_height_) {
        QLOG(ANDROID_LOG_ERROR, "appsw a6: ring %ux%u != swapchain %ux%u; a6 off (shared colour swapchain)", ring_width_,
             ring_height_, swapchain_width_, swapchain_height_);
        m29_color_failed_ = true;
        return VK_NULL_HANDLE;
      }
      for (int eye = 0; eye < 2; ++eye) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = VK_FORMAT_R8G8B8A8_SRGB;
        info.sampleCount = 1;
        info.width = swapchain_width_;
        info.height = swapchain_height_;
        info.faceCount = 1;
        info.arraySize = 1;
        info.mipCount = 1;
        const XrResult r = x.CreateSwapchain(session_, &info, &m29_color_[eye].swapchain);
        if (XR_FAILED(r)) {
          QLOG(ANDROID_LOG_ERROR, "appsw a6: colour swapchain per eye failed: %d; a6 off (shared colour swapchain)",
               int(r));
          m29_color_[eye].swapchain = XR_NULL_HANDLE;
          m29_color_failed_ = true;
          return VK_NULL_HANDLE;
        }
        uint32_t count = 0;
        x.EnumerateSwapchainImages(m29_color_[eye].swapchain, 0, &count, nullptr);
        std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        x.EnumerateSwapchainImages(m29_color_[eye].swapchain, count, &count,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        for (const auto& image : images) m29_color_[eye].images.push_back(image.image);
      }
      QLOG(ANDROID_LOG_WARN, "appsw a6: colour swapchain per eye %ux%u SRGB arraySize 1, %zu images", swapchain_width_,
           swapchain_height_, m29_color_[0].images.size());
    }
    m29_color_attempt_ = true;  // this submit carries shared copy number m29_shared_seq_ (M29ColorAfterSubmit)
    ++m29_shared_seq_;
    for (M29Color& c : m29_color_) M29PrefetchOne(c.swapchain, c.chain, 0, m29_wait_color_us_);  // poll only
    if (!m29_color_[0].chain.Ready() || !m29_color_[1].chain.Ready()) {
      ++m29_color_skip_;
      return VK_NULL_HANDLE;
    }
    const uint32_t w = swapchain_width_, h = swapchain_height_;
    d.ResetCommandBuffer(m29_color_cmd_, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(m29_color_cmd_, &begin);
    for (int eye = 0; eye < 2; ++eye) {
      // The eye window, as Frame rounds it for the shared swapchain.
      M29Rect r{0, 0, int32_t(w), int32_t(h)};
      float window[4];
      if (EyeWindow(eye, window)) {
        const int32_t x0 = int32_t(std::floor(window[0] * float(w))), y0 = int32_t(std::floor(window[1] * float(h)));
        const int32_t x1 = std::min(int32_t(std::ceil(window[2] * float(w))), int32_t(w));
        const int32_t y1 = std::min(int32_t(std::ceil(window[3] * float(h))), int32_t(h));
        if (x1 > x0 && y1 > y0 && x0 >= 0 && y0 >= 0) r = {x0, y0, x1 - x0, y1 - y0};
      }
      m29_color_[eye].pending = r;
      m29_color_[eye].pending_seq = m29_shared_seq_;
      const VkImage target = m29_color_[eye].images[m29_color_[eye].chain.index];
      VkImageMemoryBarrier before = ImageBarrier(target, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1);
      d.CmdPipelineBarrier(m29_color_cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &before);
      VkImageCopy region{};
      region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.srcOffset = {r.x, r.y, 0};
      region.extent = {uint32_t(r.w), uint32_t(r.h), 1};
      d.CmdCopyImage(m29_color_cmd_, eye == 0 ? source : source_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      VkImageMemoryBarrier after =
          ImageBarrier(target, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1);
      d.CmdPipelineBarrier(m29_color_cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           0, 0, nullptr, 0, nullptr, 1, &after);
    }
    d.EndCommandBuffer(m29_color_cmd_);
    m29_color_pending_ = true;
    return m29_color_cmd_;
  }
  // SubmitCopy, after its submit and the main release: which copy the shared swapchain now shows, and the release of
  // the eye images (also after a failed submit; their content then counts as none).
  void M29ColorAfterSubmit(bool submitted) {
    if (m29_color_attempt_) {
      m29_color_attempt_ = false;
      m29_shared_shown_seq_ = submitted ? m29_shared_seq_ : 0;
    }
    if (!m29_color_pending_) return;
    m29_color_pending_ = false;
    Xr& x = X();
    for (M29Color& c : m29_color_) {
      XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
      if (c.chain.Release()) x.ReleaseSwapchainImage(c.swapchain, &release);
      c.shown = c.pending;
      c.shown_seq = submitted ? c.pending_seq : 0;
    }
    if (!submitted) ++m29_color_fail_;
  }

  // ---- report (Run, every ~5 s) ----
  // The "; appsw ..." tail of "XR present" ("" while the probe is off and was never set up). The arm and skip are the
  // live ones (xr_appsw_skip is re-read at 1 Hz; G3 may have fallen back to the copy path, g3_mode_ 0).
  std::string M29Tail(double seconds) {
    const M29Launch& l = M29L();
    if (!l.appsw.mode) return std::string();
    const auto per = [seconds](uint32_t n) { return seconds > 0.0 ? double(n) / seconds : 0.0; };
    uint32_t skips = 0;
    for (uint32_t k : m29_skip_) skips += k;
    M29AppswConfig live = l.appsw;
    live.skip = m29_skip_mode_;
    const double interval_p50 = M29Percentile(m29_wait_interval_, 50);
    const double wait_p50 = M29Percentile(m29_wait_us_, 50), wait_p95 = M29Percentile(m29_wait_us_, 95);
    char text[1000];
    std::snprintf(text, sizeof(text),
                  "; appsw %s arm %s skip %d topo %d sets %d mv %ux%u depth %lld: withInfo %.1f/s skip %.1f/s (repeat "
                  "%u wait %u menu %u all %u) nochain %u (no set released yet %u); repeat %.1f/s new_pairs %.1f/s; writes %u "
                  "fail %u; xrWaitFrame interval p50 %.2f ms; appsw_wait_us p50 %.0f p95 %.0f n %u; endframe_fail %u "
                  "(last %d); wait budget %.1f ms cut %u; write_busy %u",
                  m29_appsw_ ? "on" : "REFUSED",
                  AppswP2ArmName(M29ArmName(live, M29G3ArmMode(g3_mode_, g3_live_), l.g3_targets)),
                  m29_skip_mode_,
                  l.appsw.topo, l.appsw.warpsets, m29_mv_w_, m29_mv_h_, (long long)m29_depth_format_,
                  per(m29_info_frames_), per(skips), m29_skip_[kM29SkipRepeat], m29_skip_[kM29SkipWait],
                  m29_skip_[kM29SkipMenu], m29_skip_[kM29SkipAll], m29_nochain_, m29_noinfo_images_,
                  per(m29_repeat_), per(m29_new_pairs_), m29_writes_, m29_write_fail_, interval_p50, wait_p50, wait_p95,
                  m29_wait_us_.n, m29_endframe_fail_, int(m29_last_endframe_), double(kM29FrameWaitBudgetNs) * 1e-6,
                  m29_budget_.cut, m29_write_busy_);
    std::string tail = text;
    tail += AppswP2Tail(seconds);  // "" unless debug.gta4.xr_appsw 2
    if (l.appsw.topo == 2) {
      const double c50 = M29Percentile(m29_wait_color_us_, 50), c95 = M29Percentile(m29_wait_color_us_, 95);
      std::snprintf(text, sizeof(text),
                    "; a6 colour per eye%s: eye_frames %u shared_frames %u copy_skip %u fail %u colour_wait_us p50 %.0f "
                    "p95 %.0f n %u",
                    m29_color_failed_ ? " FAILED" : "", m29_color_eye_frames_, m29_color_shared_frames_,
                    m29_color_skip_, m29_color_fail_, c50, c95, m29_wait_color_us_.n);
      tail += text;
    }
    m29_info_frames_ = m29_repeat_ = m29_new_pairs_ = m29_noinfo_images_ = m29_nochain_ = 0;
    m29_writes_ = m29_endframe_fail_ = m29_color_fail_ = m29_write_busy_ = m29_color_skip_ = 0;
    m29_color_eye_frames_ = m29_color_shared_frames_ = 0;
    m29_budget_.cut = 0;
    for (uint32_t& k : m29_skip_) k = 0;
    m29_wait_us_.Reset();
    m29_wait_color_us_.Reset();
    return tail;
  }

  // The m29 / perf lines (after "XR present").
  void M29Report() {
    const M29Launch& l = M29L();
    if (!l.Any()) return;
    char a[200], b[200];
    if (l.stages) {
      M29FormatPct(a, sizeof(a), "wait>pdt", m29_wait_pdt_);
      M29FormatPct(b, sizeof(b), "xr_wait_interval", m29_wait_interval_);
      QLOG(ANDROID_LOG_WARN, "m29 %s; %s", a, b);
    }
    M29ReportShared(l.convert && M29Convert() != nullptr, double(m29_offset_ns_) * 1e-6);
    m29_wait_pdt_.Reset();
    m29_wait_interval_.Reset();
    if (m29_perf_on_) {
      std::string line = "perf:";
      for (int c = 0; c < kM29PerfCount; ++c) {
        if (!m29_perf_listed_[c]) continue;
        M29Window& w = m29_perf_win_[c];
        char item[200];
        std::snprintf(item, sizeof(item), "%s %s mean %.2f p50 %.2f max %.2f last %.2f n %u unit %d invalid %u",
                      c ? ";" : "", M29PerfKey(c), w.Mean(), M29Percentile(w, 50), w.max, m29_perf_last_[c], w.n,
                      m29_perf_unit_[c], m29_perf_invalid_[c]);
        line += item;
        w.Reset();
        m29_perf_invalid_[c] = 0;
      }
      line += "; polls " + std::to_string(m29_perf_polls_) + " (sw_mode is not the synthesis oracle: VrApi ASW is)";
      m29_perf_polls_ = 0;
      QLOG(ANDROID_LOG_WARN, "%s", line.c_str());
    }
  }

  // ---- teardown (Destroy, after DeviceWaitIdle, before the session) ----
  void M29DestroyAppsw() {
    m29_info_valid_ = false;  // (vr-sw-live withdraw: no hold of an info whose swapchains go now)
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    AppswP2Destroy();  // its pass / capture first: they name the MV / depth swapchain views
    if (m29_fence_pending_ && m29_fence_) d.WaitForFences(s.device, 1, &m29_fence_, VK_TRUE, 1000000000);
    m29_fence_pending_ = false;
    // a6 colour copies go with fence_ (SubmitCopy): none may still write a colour image of ours.
    if (fence_ && m29_color_[0].swapchain != XR_NULL_HANDLE) d.WaitForFences(s.device, 1, &fence_, VK_TRUE, 1000000000);
    for (M29Set& set : m29_sets_) {
      for (int kind = 0; kind < 2; ++kind) {
        for (M29Sc& sc : kind == 0 ? set.mv : set.depth) {
          for (VkFramebuffer fb : sc.framebuffers)
            if (fb && m29vk_.DestroyFramebuffer) m29vk_.DestroyFramebuffer(s.device, fb, nullptr);
          for (VkImageView view : sc.views)
            if (view && m29vk_.DestroyImageView) m29vk_.DestroyImageView(s.device, view, nullptr);
          if (sc.swapchain != XR_NULL_HANDLE) x.DestroySwapchain(sc.swapchain);
          sc = M29Sc{};
        }
      }
    }
    for (M29Color& c : m29_color_) {
      if (c.swapchain != XR_NULL_HANDLE) x.DestroySwapchain(c.swapchain);
      c = M29Color{};
    }
    if (m29_rp_mv_ && m29vk_.DestroyRenderPass) m29vk_.DestroyRenderPass(s.device, m29_rp_mv_, nullptr);
    if (m29_rp_depth_ && m29vk_.DestroyRenderPass) m29vk_.DestroyRenderPass(s.device, m29_rp_depth_, nullptr);
    if (m29_pool_) d.DestroyCommandPool(s.device, m29_pool_, nullptr);
    if (m29_fence_) d.DestroyFence(s.device, m29_fence_, nullptr);
    m29_rp_mv_ = m29_rp_depth_ = VK_NULL_HANDLE;
    m29_pool_ = VK_NULL_HANDLE;
    m29_cmd_ = m29_color_cmd_ = VK_NULL_HANDLE;
    m29_fence_ = VK_NULL_HANDLE;
    m29_last_set_ = -1;
  }
  void M29Destroy() {
    if (!M29L().appsw.mode || !S().device) return;
    m29_appsw_ = false;
    M29DestroyAppsw();
  }
