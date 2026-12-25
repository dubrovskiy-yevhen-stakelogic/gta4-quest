// The XR thread's part of P2, included by quest_xr.cpp inside class Presenter (private), after xr_pace_presenter.inc.
// Uses P0's MV / depth swapchains, their prefetch and the SpaceWarpInfo structs (xr_m29_presenter.inc; P2 = mode 2
// forces topo 0, one set). Hooks (one line each): M29SessionCreated -> AppswP2Setup; SubmitCopy -> AppswP2BeforeSubmit
// (the MV pass in the XR-2 submit, under fence_) / AppswP2AfterSubmit (release) / AppswP2WriteCapture; M29ChainViews
// -> AppswP2ChainViews (mode 2 branch); M29AfterEndFrame -> AppswP2AfterEndFrame (trips); M29Tail -> AppswP2Tail;
// M29DestroyAppsw -> AppswP2Destroy.
// Not live (prop unset / mode 0 / 1, setup refused, tripped): every hook returns on appsw_p2_ == false and the P0
// code runs as before (a trip falls back to the mode-1 clear probe, so the info stays chained).
//
// The pass (one pre-recorded command buffer per (ring slot, MV image, depth image), recorded once, resubmitted; one
// host-coherent UBO written before the submit: only one XR-2 submit is ever in flight, CopyToSwapchain waits fence_):
//   [reset queries, timestamp 0 at BOTTOM_OF_PIPE] [MV + depth images UNDEFINED -> attachment] per eye: dynamic
//   rendering of layer `eye` (MV RGBA16F colour, depth via gl_FragDepth, test ALWAYS, stencil CLEAR 0), full-screen
//   triangle, set = the slot's depth view + UBO, push constant = eye [timestamp 1]. GPU over 2 ms 3 passes in a row or
//   over 20 ms once, or fence_ still pending 250 ms after a P2 submit (AppswP2FenceGate): "appsw p2 TRIPPED".

  struct AppswFn {
    PFN_vkCreateShaderModule CreateShaderModule = nullptr;
    PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
    PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
    PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
    PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
    PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
    PFN_vkDestroyPipeline DestroyPipeline = nullptr;
    PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
    PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
    PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
    PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
    PFN_vkFreeCommandBuffers FreeCommandBuffers = nullptr;
    PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
    PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
    PFN_vkCmdPushConstants CmdPushConstants = nullptr;
    PFN_vkCmdDraw CmdDraw = nullptr;
    PFN_vkCmdSetScissor CmdSetScissor = nullptr;  // APPSW_WIN (optional: null = mode refused)
    PFN_vkCmdBeginRendering CmdBeginRendering = nullptr;
    PFN_vkCmdEndRendering CmdEndRendering = nullptr;
    PFN_vkCreateQueryPool CreateQueryPool = nullptr;
    PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
    PFN_vkCmdResetQueryPool CmdResetQueryPool = nullptr;
    PFN_vkCmdWriteTimestamp CmdWriteTimestamp = nullptr;
    PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
  };
  struct AppswPrerec {
    int slot = -1;
    uint32_t mv = 0, depth = 0;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    XrwRect area[2] = {};  // APPSW_WIN: the renderArea per eye (empty = the whole image, today)
    bool sentinel = false;  // APPSW_WIN verify / neg: a whole-image sentinel clear before the windowed pass
  };
  struct AppswCapture {  // the private targets of a capture (same pipeline / set / UBO, TRANSFER_SRC) + readback
    VkImage mv = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
    VkDeviceMemory mv_mem = VK_NULL_HANDLE, depth_mem = VK_NULL_HANDLE;
    VkImageView mv_views[2] = {}, depth_views[2] = {};
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory buffer_mem = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize mv_bytes = 0, depth_bytes = 0;  // per kind (both layers)
    bool recorded = false, pending = false, xr = false;  // xr: the real swapchain images were copied too (dumpxr)
    // the sidecar of the pair
    AppswRec cur, prev;
    bool have_prev = false, prev_ipd_filled = false;
    uint64_t last_shown_before = 0;  // a_last_shown_id_ when the pair was decided (the hist rule's input)
    uint32_t chain_n = 0;  // capture number whose sidecar still waits for the ChainViews rects
    AppswDecision dec;
    AppswDelta delta;
    AppswDepthDesc desc;
    AppswUbo ubo{};
    M29Rect color[2], mv_rect[2];
    double sx[2] = {1, 1}, sy[2] = {1, 1};
    // the self-contained pair (AppswCaptureComplete). seen_id: the record id of this new pair's slot (0 none);
    // armed: the last new pair's colour while the request lasts and its id. No CPU copy - with P2 live the capture
    // buffer has two halves of 2 ring images (left, right); this pair's readback goes to cur_base, the armed colour
    // stays in the other half (armed_base) until the next pair is armed. armed_gen: the capture buffer's generation (a
    // reallocation loses it). The armed pair's stereo flag (armed_right) and this pair's (cur_right) are kept apart: a
    // mono N-1 before a stereo N gets no _right prev file.
    bool complete = false;
    uint64_t seen_id = 0, armed_id = 0;
    bool armed_right = false, cur_right = false;
    uint32_t armed_w = 0, armed_h = 0, armed_gen = 0;
    VkDeviceSize armed_base = 0, cur_base = 0;
    uint64_t prev_color_id = 0;  // the capture being written: the id of its xr_capture_prev_N colour (0: none)
    uint32_t skipped = 0;        // new pairs of this series that were not a complete pair
    uint32_t d2_defer = 0;       // P2 diagnostics D2: complete pairs deferred in a row (no dual depth for their cur)
  };

  bool appsw_p2_ = false;   // P2 live on the XR thread
  bool a_built_ = false;    // objects exist (destroy them)
  bool a_fallback_ = false; // P2 refused / tripped: the P0 mode-1 probe runs (AppswP2Fallback)
  AppswFn afn_;
  VkShaderModule a_vs_ = VK_NULL_HANDLE, a_fs_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout a_set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout a_layout_ = VK_NULL_HANDLE;
  VkPipeline a_pipe_ = VK_NULL_HANDLE;
  VkDescriptorPool a_dpool_ = VK_NULL_HANDLE;
  VkDescriptorSet a_sets_[kSlots] = {};
  VkImageView a_set_view_[kSlots] = {};
  VkBuffer a_ubo_buf_ = VK_NULL_HANDLE;
  VkDeviceMemory a_ubo_mem_ = VK_NULL_HANDLE;
  void* a_ubo_map_ = nullptr;
  VkQueryPool a_qp_ = VK_NULL_HANDLE;
  double a_tick_ns_ = 0.0;
  uint64_t a_tick_mask_ = ~0ull;
  VkCommandPool a_pool_ = VK_NULL_HANDLE, a_cap_pool_ = VK_NULL_HANDLE;
  VkCommandBuffer a_cap_cb_ = VK_NULL_HANDLE;
  std::vector<AppswPrerec> a_prerec_;
  uint64_t a_ring_gen_ = 0;
  bool a_stencil_ = false;
  AppswCapture a_cap_;
  // per frame
  bool a_have_dec_ = false, a_write_pending_ = false, a_wrote_frame_ = false, a_gpu_pending_ = false;
  AppswDecision a_dec_;
  AppswDelta a_delta_;
  unsigned a_ride_pairs_ = 0, a_ride_continuous_ = 0;
  float a_nearZ_ = 0.1f, a_farZ_ = 1000.0f;
  // SW2 (xr_sw2_logic.h): the hot A/B switches (debug.gta4.xr_sw2_*, 1 Hz) and the "appsw sw2" 5 s line
  quest_sw2::Ab sw2_ab_;
  int64_t sw2_read_ns_ = 0;
  bool sw2_logged_ = false;
  quest_sw2::Diag sw2_;
  bool sw2_pair_valid_ = false;  // the pose of the record of the pair this XR frame shows (AppswP2BeforeSubmit)
  double sw2_pair_q_[4] = {0, 0, 0, 1}, sw2_pair_p_[3] = {};
  bool sw2_pair_pos_ = false;
  // SWB (xr_swb_logic.h): the "appsw budget" / "appsw shake" lines (measurement only)
  quest_swb::Shake swb_shake_;
  quest_swb::Budget swb_;
  uint64_t swb_presents_ = 0;
  bool swb_presents_have_ = false;
  int64_t a_submit_ns_ = 0;
  uint64_t a_last_shown_id_ = 0;
  uint64_t a_shown_next_id_ = 0;  // this pair's id, committed to a_last_shown_id_ once submitted
  bool a_proj_logged_ = false;
  AppswAttach a_attach_;
  // APPSW_WIN (xr_appsw_win_logic.h): debug.gta4.xr_appsw_win (launch) as set up, the MV pass's sticky renderArea per
  // eye, the HOLD guard (A / B of the last released images vs every chained rect), this pair's planned area /
  // slot-depth window, the 5 s area counters and the pairs whose area changed (not pre-record misses), the windowed MV
  // pipeline (dynamic scissor = the area; only with the mode on).
  int a_win_mode_ = 0;
  XrwRect a_win_sticky_[2] = {};
  AppswWinGuard a_win_guard_;
  AppswWinArea a_win_mv_area_;
  XrwRect a_win_prev_area_[2] = {};
  uint32_t a_win_area_changes_ = 0;
  VkPipeline a_win_pipe_ = VK_NULL_HANDLE;
  // xr_appsw_logic.h AppswCadenceGuard, the RDR1 CadenceGuard port: re-submitted pairs (set by Frame as xr_frame_stale_
  // = AppswStale) inside the half-rate loop; more than 7 of the last 72 suspend the space-warp info (5 s doubling to 40
  // s): the runtime returns to 72 Hz. OFF by default like RDR1 (SpaceWarp.h guardEnabled_{0}):
  // debug.gta4.xr_appsw_guard empty / 0 = off, a non-zero integer = on (AppswGuardOn, read 1 Hz).
  AppswCadenceGuard a_guard_;
  bool a_guard_on_ = false;
  // vr-sw-live withdraw (xr_sw_live_logic.h, debug.gta4.xr_appsw_withdraw read with the guard prop): the policy, its
  // first line logged, pairs whose MV pass the withheld guard skipped.
  int a_withdraw_ = quest_swl::kWithdrawRdr1;
  bool a_withdraw_logged_ = false;
  uint32_t a_prod_paused_ = 0;
  int64_t a_guard_read_ns_ = 0;
  uint32_t a_guard_frames_ = 0;  // XR frames whose info the guard withheld (5 s, the trip line / posecheck)
  AppswTrip a_trip_;
  AppswCutTracker a_cuts_;
  // xr_appsw_actors.inc / xr_appsw_actors_logic.h, the RDR1 SpaceWarpActors.h port: actor / vehicle rigid motion
  // blocks in the UBO. debug.gta4.xr_appsw_actors read at 1 Hz (SwProp: ON RDR1 with the prop empty = "1"); on = the
  // prop 1 && the camera FIFO && P2 && not tripped (g_appsw_actors: the title's scan). a_act_q_: the blocks of the
  // pass per query base (the GPU trip of the pass that had them).
  bool a_act_on_ = false;
  int64_t a_act_read_ns_ = 0;
  quest_actors::ActorGpuTrip a_act_trip_;
  quest_actors::BlockStats a_act_st_;
  uint32_t a_act_q_[kSlots + 1] = {};
  // a cutscene's cast (xr_appsw_cast_logic.h): its own trip (then one box per ped); parts of the pass per query base
  quest_actors::ActorGpuTrip a_cast_trip_;
  quest_actors::CastStats a_cast_st_;
  uint32_t a_cast_q_[kSlots + 1] = {};
  uint32_t a_cast_parts_ = 0;  // of the pass being written
  uint32_t a_cast_pairs_ = 0, a_scene_cuts_ = 0, a_scene_cuts_only_ = 0;
  M29Window a_cast_gpu_us_;
  uint32_t a_act_pairs_ = 0, a_act_blocked_ = 0, a_act_blocks_ = 0, a_act_noset_ = 0, a_act_trip_n_ = 0;
  M29Window a_act_gpu_us_;  // MV pass GPU time of passes with actor blocks (the 5 s line)
  // 5 s counters (tail)
  uint32_t a_reason_[kAppswReasonCount] = {}, a_skip_[kAppswReasonCount] = {}, a_writes_ = 0, a_write_fail_ = 0,
           a_write_fail_total_ = 0, a_detached_ = 0, a_nohook_ = 0, a_gpu_lost_ = 0, a_prerec_records_ = 0,
           a_prerec_hits_ = 0, a_reproj_fail_ = 0, a_delta_fail_ = 0, a_caps_ = 0, a_cut_why_[4] = {},
           a_prev_ipd_fill_ = 0, a_poll_ok_ = 0, a_poll_fail_ = 0, a_cap_skips_ = 0;
  // a_cap_us_: the XR thread's stall per capture-requested copy (fence wait + files)
  M29Window a_gpu_us_, a_dp_m_, a_da_deg_, a_jerk_t_, a_jerk_r_, a_poll_us_, a_cap_us_;
  bool a_tid_logged_ = false;
  // xr_inflight_presenter.inc: with the XR-2 latch (Xr2Latch() at Build) the UBO and the timestamp pair are per ring
  // slot (a pass of slot i reads UBO region i and writes queries 2i / 2i+1; a slot is held until its own fence
  // signalled, so a region / pair is never rewritten under a pending pass). Off: one region, queries 0 / 1.
  bool a_slot_res_ = false;
  VkDeviceSize a_ubo_stride_ = 0;
  int a_next_qbase_ = 0, a_gpu_qbase_ = 0;  // the pass being added / the pending one (a_gpu_pending_)
  VkDeviceSize AppswUboOffset(int slot) const { return a_slot_res_ ? a_ubo_stride_ * VkDeviceSize(slot) : 0; }
  int AppswQueryBase(int slot) const { return a_slot_res_ ? 2 * slot : 0; }

  // ---- setup (M29SessionCreated, after M29AppswSetup made the MV / depth swapchains) ----
  template <typename T>
  bool AppswLoad(const char* name, T& out) {
    out = reinterpret_cast<T>(S().vk.gdpa(S().device, name));
    return out != nullptr;
  }
  void AppswP2Refuse(const char* why) {
    QLOG(ANDROID_LOG_ERROR, "appsw p2 refused: %s; mode 1 probe (zero MV, far depth, skip %d) instead", why,
         AppswFallbackSkip(M29L().appsw.skip_set, M29L().appsw.skip));
    AppswP2Fallback();
  }
  void AppswP2Setup() {
    if (!AppswL().on || !m29_appsw_) return;
    a_fallback_ = false;  // (a new session: no trip, cut or attach state of an earlier one)
    a_trip_ = AppswTrip{};
    a_act_trip_ = quest_actors::ActorGpuTrip{};
    a_act_on_ = false;
    a_act_read_ns_ = 0;
    a_attach_ = AppswAttach{};
    a_cuts_ = AppswCutTracker{};
    a_last_shown_id_ = 0;
    a_cap_.chain_n = 0;
    a_cap_.armed_id = a_cap_.prev_color_id = 0;
    a_cap_.skipped = 0;
    if (!AppswP2Build()) {
      AppswP2Refuse("setup");
      return;
    }
    {
      AppswShared& a = AppswS();
      std::lock_guard<std::mutex> lock(a.m);
      a.mv_w = m29_mv_w_;
      a.mv_h = m29_mv_h_;
    }
    a_win_mode_ = g_appsw_win_mode.load(std::memory_order_relaxed);  // APPSW_WIN (0 = today)
    if (a_win_mode_ != kAppswWinOff && !a_win_pipe_) [[unlikely]] {  // (no scissored pipeline, no lever)
      QLOG(ANDROID_LOG_ERROR, "appsw win: mode %d refused: the windowed MV pipeline failed; whole writes (off)",
           a_win_mode_);
      a_win_mode_ = kAppswWinOff;
      g_appsw_win_mode.store(kAppswWinOff, std::memory_order_relaxed);  // (the recorder too: before g_appsw_rec)
    }
    a_win_sticky_[0] = a_win_sticky_[1] = XrwRect{};
    a_win_guard_ = AppswWinGuard{};
    a_win_mv_area_.Reset();
    a_win_prev_area_[0] = a_win_prev_area_[1] = XrwRect{};
    a_win_area_changes_ = 0;
    appsw_p2_ = true;
    g_appsw_p2.store(true, std::memory_order_relaxed);
    g_appsw_rec.store(true, std::memory_order_relaxed);
    const AppswP2Config& c = AppswL().cfg;
    QLOG(ANDROID_LOG_WARN,
         "appsw p2 on: mv %ux%u RGBA16F + depth format %lld (gl_FragDepth%s), slot depth R32F x2, timestamps %.3f ns; "
         "mvy %d depth %d skip %d delta %d hist %d mvscale %d dumpxr %d cut %.3f m %.2f deg fov %.3f rel %.2f; trips: "
         "gpu > %.1f ms %d in a row or > %.0f ms once (recorder / XR), fence > %lld ms",
         m29_mv_w_, m29_mv_h_, (long long)m29_depth_format_, a_stencil_ ? ", stencil cleared" : "", a_tick_ns_, c.mvy,
         c.depth, m29_skip_mode_, c.delta, c.hist, c.mvscale, c.dumpxr, c.cut.m, c.cut.deg, c.cut.fov, c.cut.rel,
         AppswGpuGuard::kGpuLimitMs, AppswGpuGuard::kConsecutive, AppswGpuGuard::kGpuHardMs,
         (long long)(AppswTrip::kFenceLimitNs / 1000000));
  }
  bool AppswP2Build() {
    State& s = S();
    Device& d = s.vk;
    AppswFn& f = afn_;
    a_built_ = true;
    bool ok = AppswLoad("vkCreateShaderModule", f.CreateShaderModule) &&
              AppswLoad("vkDestroyShaderModule", f.DestroyShaderModule) &&
              AppswLoad("vkCreateDescriptorSetLayout", f.CreateDescriptorSetLayout) &&
              AppswLoad("vkDestroyDescriptorSetLayout", f.DestroyDescriptorSetLayout) &&
              AppswLoad("vkCreatePipelineLayout", f.CreatePipelineLayout) &&
              AppswLoad("vkDestroyPipelineLayout", f.DestroyPipelineLayout) &&
              AppswLoad("vkCreateGraphicsPipelines", f.CreateGraphicsPipelines) &&
              AppswLoad("vkDestroyPipeline", f.DestroyPipeline) &&
              AppswLoad("vkCreateDescriptorPool", f.CreateDescriptorPool) &&
              AppswLoad("vkDestroyDescriptorPool", f.DestroyDescriptorPool) &&
              AppswLoad("vkAllocateDescriptorSets", f.AllocateDescriptorSets) &&
              AppswLoad("vkUpdateDescriptorSets", f.UpdateDescriptorSets) &&
              AppswLoad("vkFreeCommandBuffers", f.FreeCommandBuffers) &&
              AppswLoad("vkCmdBindPipeline", f.CmdBindPipeline) &&
              AppswLoad("vkCmdBindDescriptorSets", f.CmdBindDescriptorSets) &&
              AppswLoad("vkCmdPushConstants", f.CmdPushConstants) && AppswLoad("vkCmdDraw", f.CmdDraw) &&
              AppswLoad("vkCreateQueryPool", f.CreateQueryPool) && AppswLoad("vkDestroyQueryPool", f.DestroyQueryPool) &&
              AppswLoad("vkCmdResetQueryPool", f.CmdResetQueryPool) &&
              AppswLoad("vkCmdWriteTimestamp", f.CmdWriteTimestamp) &&
              AppswLoad("vkGetQueryPoolResults", f.GetQueryPoolResults);
    if (ok && !(AppswLoad("vkCmdBeginRendering", f.CmdBeginRendering) &&
                AppswLoad("vkCmdEndRendering", f.CmdEndRendering))) {
      ok = AppswLoad("vkCmdBeginRenderingKHR", f.CmdBeginRendering) &&
           AppswLoad("vkCmdEndRenderingKHR", f.CmdEndRendering);
    }
    if (!ok) {
      QLOG(ANDROID_LOG_ERROR, "appsw p2: Vulkan functions missing (dynamic rendering / queries)");
      return false;
    }
    if (g_appsw_win_mode.load(std::memory_order_relaxed) != kAppswWinOff) [[unlikely]]
      AppswLoad("vkCmdSetScissor", f.CmdSetScissor);  // APPSW_WIN (the windowed MV pipeline only)
    // Timestamps on the XR queue's family (GPU hang safety: no new GPU pass without its trip).
    {
      const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
          s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceProperties"));
      const auto queue_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
          s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
      uint32_t bits = 0;
      VkDeviceSize ubo_align = 256;  // (the per-slot UBO regions; the spec's maximum)
      if (properties && queue_properties) {
        VkPhysicalDeviceProperties p{};
        properties(s.physical, &p);
        a_tick_ns_ = double(p.limits.timestampPeriod);
        if (p.limits.minUniformBufferOffsetAlignment) ubo_align = p.limits.minUniformBufferOffsetAlignment;
        uint32_t n = 0;
        queue_properties(s.physical, &n, nullptr);
        std::vector<VkQueueFamilyProperties> fam(n);
        queue_properties(s.physical, &n, fam.data());
        bits = s.family < n ? fam[s.family].timestampValidBits : 0;
      }
      if (!bits || !(a_tick_ns_ > 0.0)) {
        QLOG(ANDROID_LOG_ERROR, "appsw p2: no timestamps on the XR queue family: no MV pass without its trip");
        return false;
      }
      a_tick_mask_ = bits >= 64 ? ~0ull : (1ull << bits) - 1;
      a_slot_res_ = Xr2Latch();  // Per-slot UBO regions / timestamp pairs
      a_ubo_stride_ = (VkDeviceSize(sizeof(AppswUbo)) + ubo_align - 1) / ubo_align * ubo_align;
      VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      q.queryType = VK_QUERY_TYPE_TIMESTAMP;
      q.queryCount = a_slot_res_ ? uint32_t(2 * kSlots) : 2u;
      if (f.CreateQueryPool(s.device, &q, nullptr, &a_qp_) != VK_SUCCESS) {
        a_qp_ = VK_NULL_HANDLE;
        return false;
      }
    }
    const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule* out) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = bytes;
      info.pCode = code;
      return f.CreateShaderModule(s.device, &info, nullptr, out) == VK_SUCCESS;
    };
    if (!quest_nd::kXrG3SpvValid || !quest_nd::kXrAppswSpvValid ||
        !module(quest_nd::kXrG3VsSpv, sizeof(quest_nd::kXrG3VsSpv), &a_vs_) ||
        !module(quest_nd::kXrAppswMvFsSpv, sizeof(quest_nd::kXrAppswMvFsSpv), &a_fs_)) {
      QLOG(ANDROID_LOG_ERROR, "appsw p2: shader modules failed");
      return false;
    }
    VkDescriptorSetLayoutBinding bindings[2] = {};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 2;
    set_info.pBindings = bindings;
    if (f.CreateDescriptorSetLayout(s.device, &set_info, nullptr, &a_set_layout_) != VK_SUCCESS) return false;
    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &a_set_layout_;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (f.CreatePipelineLayout(s.device, &layout_info, nullptr, &a_layout_) != VK_SUCCESS) return false;
    // The pipeline: MV RGBA16F + the depth swapchain's format, test ALWAYS + write (gl_FragDepth), fixed MV extent.
    a_stencil_ = M29DepthHasStencil(m29_depth_format_);
    {
      VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                   {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
      stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
      stages[0].module = a_vs_;
      stages[0].pName = "main";
      stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
      stages[1].module = a_fs_;
      stages[1].pName = "main";
      VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
      VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
      assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      VkViewport viewport{0.0f, 0.0f, float(m29_mv_w_), float(m29_mv_h_), 0.0f, 1.0f};
      VkRect2D scissor{{0, 0}, {m29_mv_w_, m29_mv_h_}};
      VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
      viewport_state.viewportCount = 1;
      viewport_state.pViewports = &viewport;
      viewport_state.scissorCount = 1;
      viewport_state.pScissors = &scissor;
      VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
      raster.polygonMode = VK_POLYGON_MODE_FILL;
      raster.cullMode = VK_CULL_MODE_NONE;
      raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
      raster.lineWidth = 1.0f;
      VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
      multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
      VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
      depth.depthTestEnable = VK_TRUE;
      depth.depthWriteEnable = VK_TRUE;
      depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
      VkPipelineColorBlendAttachmentState blend_attachment{};
      blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
      VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
      blend.attachmentCount = 1;
      blend.pAttachments = &blend_attachment;
      const VkFormat color_format = VK_FORMAT_R16G16B16A16_SFLOAT;
      VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
      rendering.colorAttachmentCount = 1;
      rendering.pColorAttachmentFormats = &color_format;
      rendering.depthAttachmentFormat = VkFormat(m29_depth_format_);
      rendering.stencilAttachmentFormat = a_stencil_ ? VkFormat(m29_depth_format_) : VK_FORMAT_UNDEFINED;
      VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
      info.pNext = &rendering;
      info.stageCount = 2;
      info.pStages = stages;
      info.pVertexInputState = &vertex;
      info.pInputAssemblyState = &assembly;
      info.pViewportState = &viewport_state;
      info.pRasterizationState = &raster;
      info.pMultisampleState = &multisample;
      info.pDepthStencilState = &depth;
      info.pColorBlendState = &blend;
      info.layout = a_layout_;
      if (f.CreateGraphicsPipelines(s.device, VK_NULL_HANDLE, 1, &info, nullptr, &a_pipe_) != VK_SUCCESS) {
        a_pipe_ = VK_NULL_HANDLE;
        QLOG(ANDROID_LOG_ERROR, "appsw p2: pipeline creation failed");
        return false;
      }
      // APPSW_WIN (debug.gta4.xr_appsw_win != 0 only): the same pipeline with a dynamic scissor, set to the renderArea
      // - the render area does not clip rasterization by itself (Vulkan: the application keeps rendering inside it).
      // Failure: the mode is refused at AppswP2Setup (whole writes); a_pipe_ is untouched.
      if (g_appsw_win_mode.load(std::memory_order_relaxed) != kAppswWinOff && f.CmdSetScissor) [[unlikely]] {
        const VkDynamicState dyn_states[1] = {VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = 1;
        dyn.pDynamicStates = dyn_states;
        info.pDynamicState = &dyn;
        if (f.CreateGraphicsPipelines(s.device, VK_NULL_HANDLE, 1, &info, nullptr, &a_win_pipe_) != VK_SUCCESS)
          a_win_pipe_ = VK_NULL_HANDLE;
        info.pDynamicState = nullptr;
      }
    }
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, uint32_t(kSlots)},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, uint32_t(kSlots)}};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = kSlots;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = sizes;
    if (f.CreateDescriptorPool(s.device, &pool_info, nullptr, &a_dpool_) != VK_SUCCESS) return false;
    VkDescriptorSetLayout layouts[kSlots];
    for (VkDescriptorSetLayout& l : layouts) l = a_set_layout_;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = a_dpool_;
    alloc.descriptorSetCount = kSlots;
    alloc.pSetLayouts = layouts;
    if (f.AllocateDescriptorSets(s.device, &alloc, a_sets_) != VK_SUCCESS) return false;
    // UBO (host coherent; written before each P2 submit, one XR-2 submit in flight).
    {
      VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
      info.size = a_slot_res_ ? a_ubo_stride_ * kSlots : sizeof(AppswUbo);  // (latch: one region per slot)
      info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
      if (d.CreateBuffer(s.device, &info, nullptr, &a_ubo_buf_) != VK_SUCCESS) return false;
      VkMemoryRequirements req;
      d.GetBufferMemoryRequirements(s.device, a_ubo_buf_, &req);
      VkMemoryAllocateInfo mem{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      mem.allocationSize = req.size;
      mem.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
      if (mem.memoryTypeIndex == UINT32_MAX || d.AllocateMemory(s.device, &mem, nullptr, &a_ubo_mem_) != VK_SUCCESS ||
          d.BindBufferMemory(s.device, a_ubo_buf_, a_ubo_mem_, 0) != VK_SUCCESS ||
          d.MapMemory(s.device, a_ubo_mem_, 0, VK_WHOLE_SIZE, 0, &a_ubo_map_) != VK_SUCCESS)
        return false;
      std::memset(a_ubo_map_, 0, size_t(info.size));
      for (int i = 0; i < kSlots; ++i) {
        const VkDescriptorSet set = a_sets_[i];
        VkDescriptorBufferInfo buffer{a_ubo_buf_, AppswUboOffset(i), sizeof(AppswUbo)};  // (offset 0 when off)
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = 1;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w.pBufferInfo = &buffer;
        f.UpdateDescriptorSets(s.device, 1, &w, 0, nullptr);
      }
    }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = 0;  // pre-recorded, resubmitted; freed as a set
    cp.queueFamilyIndex = s.family;
    if (d.CreateCommandPool(s.device, &cp, nullptr, &a_pool_) != VK_SUCCESS) return false;
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (d.CreateCommandPool(s.device, &cp, nullptr, &a_cap_pool_) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cb.commandPool = a_cap_pool_;
    cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cb.commandBufferCount = 1;
    if (d.AllocateCommandBuffers(s.device, &cb, &a_cap_cb_) != VK_SUCCESS) return false;
    a_ring_gen_ = ring_generation_;
    return true;
  }

  // ---- the pass ----
  void AppswP2Barriers(VkCommandBuffer cb, VkImage mv, VkImage depth) {
    VkImageMemoryBarrier b[2] = {
        ImageBarrier(mv, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2),
        ImageBarrier(depth, 0, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 2)};
    b[1].subresourceRange.aspectMask =
        VK_IMAGE_ASPECT_DEPTH_BIT | (a_stencil_ ? VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
    S().vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                              0, 0, nullptr, 0, nullptr, 2, b);
  }
  // APPSW_WIN: `area` (nullptr = the whole image, today; the capture's private pass always) = the renderArea per eye;
  // `sentinel` (verify / neg) clears the whole MV / depth layer to the sentinels first (outside the window the runtime
  // would then read the sentinel, never stale data).
  void AppswP2Draws(VkCommandBuffer cb, int slot, const VkImageView mv_views[2], const VkImageView depth_views[2],
                    const XrwRect* area = nullptr, bool sentinel = false) {
    AppswFn& f = afn_;
    if (sentinel) [[unlikely]]
      AppswWinSentinelClear(cb, mv_views, depth_views);
    for (int eye = 0; eye < 2; ++eye) {
      VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      color.imageView = mv_views[eye];
      color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // every texel is written (full-screen triangle)
      color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      depth.imageView = depth_views[eye];
      depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      depth.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // test ALWAYS + write
      depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingAttachmentInfo stencil = depth;
      stencil.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      stencil.clearValue.depthStencil = {0.0f, 0};
      VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
      info.renderArea = {{0, 0}, {m29_mv_w_, m29_mv_h_}};
      // APPSW_WIN: the runtime's window (+ guard) as renderArea AND scissor (the windowed pipeline's dynamic
      // scissor; a_win_pipe_ exists whenever the mode is on, AppswP2Setup)
      const bool win = area && !XrwEmpty(area[eye]) && a_win_pipe_;
      AppswWinVkRect wr;
      if (win) [[unlikely]] {
        wr = AppswWinVk(area[eye]);
        info.renderArea = {{wr.x, wr.y}, {wr.w, wr.h}};
      }
      info.layerCount = 1;
      info.colorAttachmentCount = 1;
      info.pColorAttachments = &color;
      info.pDepthAttachment = &depth;
      info.pStencilAttachment = a_stencil_ ? &stencil : nullptr;
      f.CmdBeginRendering(cb, &info);
      if (win) [[unlikely]] {
        f.CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, a_win_pipe_);
        const VkRect2D scissor{{wr.x, wr.y}, {wr.w, wr.h}};
        f.CmdSetScissor(cb, 0, 1, &scissor);
      } else {
        f.CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, a_pipe_);
      }
      f.CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, a_layout_, 0, 1, &a_sets_[slot], 0, nullptr);
      const int32_t e = eye;
      f.CmdPushConstants(cb, a_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &e);
      f.CmdDraw(cb, 3, 1, 0, 0);
      f.CmdEndRendering(cb);
    }
  }
  // APPSW_WIN verify / neg (debug.gta4.xr_appsw_win 2 / 3): per eye a whole-image pass that only clears (MV =
  // kAppswWinMvSentinel, alpha -1; depth 0, stencil 0), then an attachment -> attachment barrier for the windowed pass.
  // Never with the lever alone (mode 1) or off.
  void AppswWinSentinelClear(VkCommandBuffer cb, const VkImageView mv_views[2], const VkImageView depth_views[2]) {
    AppswFn& f = afn_;
    for (int eye = 0; eye < 2; ++eye) {
      VkRenderingAttachmentInfo color{};
      color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
      color.imageView = mv_views[eye];
      color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      color.clearValue.color = {{kAppswWinMvSentinel, kAppswWinMvSentinel, kAppswWinMvSentinel, -1.0f}};
      VkRenderingAttachmentInfo depth{};
      depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
      depth.imageView = depth_views[eye];
      depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      depth.clearValue.depthStencil = {0.0f, 0};
      VkRenderingInfo info{};
      info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
      info.renderArea = {{0, 0}, {m29_mv_w_, m29_mv_h_}};
      info.layerCount = 1;
      info.colorAttachmentCount = 1;
      info.pColorAttachments = &color;
      info.pDepthAttachment = &depth;
      info.pStencilAttachment = a_stencil_ ? &depth : nullptr;
      f.CmdBeginRendering(cb, &info);
      f.CmdEndRendering(cb);
    }
    VkMemoryBarrier m{};
    m.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    m.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    m.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    S().vk.CmdPipelineBarrier(cb, stages, stages, 0, 1, &m, 0, nullptr, 0, nullptr);
  }
  // `area` (APPSW_WIN; nullptr = the whole image, today's key): part of the key with the sentinel flag.
  VkCommandBuffer AppswP2Prerec(int slot, uint32_t mv_index, uint32_t depth_index, const XrwRect* area = nullptr,
                                bool sentinel = false) {
    const XrwRect none[2] = {XrwRect{}, XrwRect{}};
    const XrwRect* key = area ? area : none;
    for (const AppswPrerec& p : a_prerec_) {
      if (p.slot == slot && p.mv == mv_index && p.depth == depth_index && p.area[0] == key[0] &&
          p.area[1] == key[1] && p.sentinel == sentinel) {
        ++a_prerec_hits_;
        return p.cb;
      }
    }
    if (a_prerec_.size() >= 64) AppswP2DropPrerec();
    State& s = S();
    Device& d = s.vk;
    const M29Sc& mv = m29_sets_[0].mv[0];
    const M29Sc& dp = m29_sets_[0].depth[0];
    if (mv_index >= mv.images.size() || depth_index >= dp.images.size()) return VK_NULL_HANDLE;
    AppswPrerec p;
    p.slot = slot;
    p.mv = mv_index;
    p.depth = depth_index;
    p.area[0] = key[0];
    p.area[1] = key[1];
    p.sentinel = sentinel;
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool = a_pool_;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = 0;  // resubmitted; never pending twice (fence_)
    if (d.AllocateCommandBuffers(s.device, &info, &p.cb) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (d.BeginCommandBuffer(p.cb, &begin) != VK_SUCCESS) {
      afn_.FreeCommandBuffers(s.device, a_pool_, 1, &p.cb);
      return VK_NULL_HANDLE;
    }
    const uint32_t qbase = uint32_t(AppswQueryBase(slot));  // 0 unless the latch is on
    afn_.CmdResetQueryPool(p.cb, a_qp_, qbase, 2);
    // T0 at BOTTOM_OF_PIPE = after every earlier command of this submit (the colour copy, a6) is done, as the
    // recorder's; TOP_OF_PIPE could land before them and count their tail.
    afn_.CmdWriteTimestamp(p.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, a_qp_, qbase);
    AppswP2Barriers(p.cb, mv.images[mv_index], dp.images[depth_index]);
    const VkImageView mv_views[2] = {mv.views[size_t(mv_index) * 2], mv.views[size_t(mv_index) * 2 + 1]};
    const VkImageView dp_views[2] = {dp.views[size_t(depth_index) * 2], dp.views[size_t(depth_index) * 2 + 1]};
    AppswP2Draws(p.cb, slot, mv_views, dp_views, area, sentinel);
    afn_.CmdWriteTimestamp(p.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, a_qp_, qbase + 1);
    if (d.EndCommandBuffer(p.cb) != VK_SUCCESS) {
      afn_.FreeCommandBuffers(s.device, a_pool_, 1, &p.cb);
      return VK_NULL_HANDLE;
    }
    ++a_prerec_records_;
    a_prerec_.push_back(p);
    return p.cb;
  }
  // Nothing of them may be pending (callers: after fence_, or after DeviceWaitIdle; with the XR-2 latch other
  // slots' passes may still be in flight - wait for them first). False = a record is left unproven (a D1 wait
  // error): nothing is freed (its pass may still run); the caller adds no pass.
  bool AppswP2DropPrerec() {
    if (!Xr2Drain(quest_xr2::kDrainP2)) return false;  // (nothing unless the latch is on and a record is pending)
    for (const AppswPrerec& p : a_prerec_) afn_.FreeCommandBuffers(S().device, a_pool_, 1, &p.cb);
    a_prerec_.clear();
    return true;
  }

  // ---- per new pair (SubmitCopy, fence_ signalled, before the submit) ----
  void AppswP2BeforeSubmit(int index, bool capture, VkCommandBuffer* commands, uint32_t* count) {
    a_have_dec_ = false;
    a_write_pending_ = false;
    a_shown_next_id_ = 0;
    a_cap_.recorded = false;
    a_cap_.complete = false;
    a_cap_.seen_id = 0;
    if (!appsw_p2_ || index < 0 || index >= kSlots) return;
    AppswP2Poll(true);  // CopyToSwapchain waited fence_: the last pass's timestamps
    AppswP2CheckRecTrip();
    // (vr-sw-live: row OFF - the last pass reaped above, no new one; withdraw: RDR1 producing() = active && !overBudget,
    // so no MV pass / MV-depth acquire+release while the guard withholds the info, except the arm)
    if (!appsw_p2_ || !quest_swl::Producing(a_withdraw_, sw_gate_, a_guard_on_ && a_guard_.suspended(uint64_t(M29MonoNs())))) {
      if (appsw_p2_ && sw_gate_) ++a_prod_paused_;
      return;
    }
    AppswActorsTick();
    State& s = S();
    if (a_ring_gen_ != ring_generation_) {  // a new ring: other slot depths (views) - re-bind, re-record
      if (!AppswP2DropPrerec()) return;  // (a record unproven - no pass this pair, retried on the next)
      for (VkImageView& v : a_set_view_) v = VK_NULL_HANDLE;
      a_ring_gen_ = ring_generation_;
    }
    Sw2Tick();
    const AppswP2Config cfg = quest_sw2::Effective(AppswL().cfg, sw2_ab_);  // (SW2: the launch config + hot A/B)
    AppswSlotRec sr;
    AppswRec prev, prev2;
    bool have_prev = false, have_prev2 = false, hist_gap = false;
    VkImageView view = VK_NULL_HANDLE;
    XrwRect win_b[2] = {};  // APPSW_WIN: the slot depth's recorder window (B; empty = whole)
    {
      AppswShared& a = AppswS();
      std::lock_guard<std::mutex> lock(a.m);
      sr = a.slot[index];
      view = a.slot_depth[index].view;
      if (a_win_mode_ != kAppswWinOff) [[unlikely]] {
        a.sw_w = swapchain_width_;  // (the recorder's AppswRecWindow scales the eye window with it)
        a.sw_h = swapchain_height_;
        for (int e = 0; e < 2; ++e) win_b[e] = AppswWinSlotB(a.slot_depth_win[index][e], m29_mv_w_, m29_mv_h_);
      }
      if (sr.valid) {
        // hist 0: the newest scene frame <= 4 ids back; hist 1 (RDR1 rule): the last SHOWN frame's own record
        // (when it has a scene).
        const AppswRec* p = cfg.hist == 1 ? a.hist.LastShown(sr.rec.id, a_last_shown_id_)
                                          : a.hist.PrevScene(sr.rec.id, kAppswMaxGap);
        if (p) {
          prev = *p;
          have_prev = true;
          // a rendered frame without a scene between them (nocam): MV over two intervals -> gap
          hist_gap = cfg.hist != 1 && AppswHistGap(a.hist, sr.rec.id, p->id);
          if (const AppswRec* p2 = a.hist.PrevScene(p->id, kAppswMaxGap)) {
            prev2 = *p2;
            have_prev2 = true;
          }
        }
      }
    }
    const AppswRec& cur = sr.rec;
    if (capture && sr.valid) a_cap_.seen_id = cur.id;
    // an untagged N-1 / N-2 has no ipd (0 = a fake ipd translation of the right eye): it takes N's.
    if (have_prev && AppswPrevIpdFill(cur, &prev)) ++a_prev_ipd_fill_;
    if (have_prev2) AppswPrevIpdFill(cur, &prev2);
    const AppswDepthDesc desc = sr.valid ? AppswDescribeDepth(cur.P, cfg.depth) : AppswDepthDesc{};
    if (sr.valid && cur.Scene() && !desc.ok && !a_proj_logged_) {
      a_proj_logged_ = true;
      QLOG(ANDROID_LOG_ERROR,
           "appsw p2 proj: guest P not a reverse-Z perspective (near %.3f far %.1f reversed %d, P5 %.4f P10 %.6g P11 %.3f "
           "P14 %.6g): such frames go as noscene",
           desc.near_m, desc.far_m, int(desc.reversed), double(cur.P[5]), double(cur.P[10]), double(cur.P[11]),
           double(cur.P[14]));
    }
    AppswDecideIn in;
    in.skip_mode = m29_skip_mode_;
    in.new_pair = true;
    in.menu = menu::Visible();
    in.scene = sr.valid && cur.Scene() && desc.ok;
    in.cam_missing = sr.valid && !(cur.has_view && cur.has_proj);  // `nocam` when the depth is there
    in.hist = have_prev;
    in.hist_gap = hist_gap;
    const bool has_right = s.slots[index].has_right;  // kReading: the XR thread owns the slot
    in.depth = sr.valid && sr.copied && view && (cur.depth & kAppswDepthLeft) &&
               ((cur.depth & kAppswDepthRight) || ((cur.depth & kAppswDepthMono) && !has_right));
    // The prefetch after xrEndFrame left ~20 % of the waits timed out; poll the MV / depth images again here (<=
    // kAppswPollNs for both) instead of deciding `wait` on the stale chain state.
    if (AppswPollWanted(sr.valid, in.menu, M29SetReady(0))) {
      const int64_t t0 = M29MonoNs();
      M29Sc& mv_sc = m29_sets_[0].mv[0];
      M29Sc& dp_sc = m29_sets_[0].depth[0];
      M29PrefetchOne(mv_sc.swapchain, mv_sc.chain, kAppswPollNs, a_poll_us_);
      M29PrefetchOne(dp_sc.swapchain, dp_sc.chain, std::max<int64_t>(kAppswPollNs - (M29MonoNs() - t0), 0),
                     a_poll_us_);
      ++(M29SetReady(0) ? a_poll_ok_ : a_poll_fail_);
    }
    in.set_ready = M29SetReady(0);
    in.mvwait_skip = cfg.mvwait_skip != 0;  // debug.gta4.xr_appsw_mvwait_skip (unset: 0, today)
    static const bool ride = [] {
      char model[PROP_VALUE_MAX]{}, prop[PROP_VALUE_MAX]{};
      __system_property_get("ro.product.model", model);
      __system_property_get("debug.gta4.xr_ride", prop);
      return !std::strcmp(model,"Quest 3") && (!prop[0] || !std::strcmp(prop,"1"));
    }();
    static const bool time_check = [] {
      char prop[PROP_VALUE_MAX]{};
      __system_property_get("debug.gta4.xr_ride_time", prop);
      return !prop[0] || !std::strcmp(prop,"1");
    }();
    const bool vehicle_frame = ride && cfg.delta == 1 && sw2_ab_.mvcam == quest_sw2::kCamFull &&
        !hist_gap && !quest_cutscene::g_active.load(std::memory_order_relaxed);
    if (in.scene && in.hist && !(in.hist_gap && in.skip_mode != kAppswSkipStrict)) {  // (a gap pair: no delta)
      const AppswCutInfo cut = a_cuts_.Step(have_prev2 ? &prev2 : nullptr, prev, cur, cfg.cut,
          vehicle_frame && time_check && !in.menu && in.depth && in.set_ready);
      if (cut.continuous_ride) ++a_ride_continuous_;
      // a cutscene's own cuts too: a cut to a near camera passes the pose thresholds, the scene still changes
      const bool scene_cut = a_act_on_ && ActorSceneChanged(cur.cam_seq, prev.cam_seq);
      if (scene_cut) ++(cut.why ? a_scene_cuts_ : a_scene_cuts_only_);
      in.cut = cut.why != 0 || scene_cut;
      a_dp_m_.Add(cut.d.Metres());
      a_da_deg_.Add(cut.d.Degrees());
      if (cut.have_n2) {
        a_jerk_t_.Add(cut.jerk_t);
        a_jerk_r_.Add(cut.jerk_r);
      }
      for (int b = 0; b < 4; ++b)
        if (cut.why & (1u << b)) ++a_cut_why_[b];
    }
    a_dec_ = AppswP2Decide(in);
    a_have_dec_ = true;
    const uint64_t last_shown_before = a_last_shown_id_;
    // The hist 1 rule's "last shown" moves only for a submitted copy (AppswP2AfterSubmit), not here, before the submit
    // (a failed one would make a pair that never reached the display N-1)
    if (sr.valid) a_shown_next_id_ = cur.id;
    a_delta_ = AppswDelta{};
    a_delta_.ok = true;  // identity
    if (a_dec_.delta) {
      const AppswDelta dd = AppswDeltaPose(prev, cur, cfg.delta);
      if (dd.ok) {
        a_delta_ = dd;
        // Apply only to the compositor payload. The cut tracker above,
        // history, camera reprojection and actor blocks use world poses.
        if (vehicle_frame && !a_dec_.skip_bit && !a_dec_.zero_mv && !in.cut &&
            AppswRideDelta(prev, cur, a_delta_)) ++a_ride_pairs_;
      } else {
        ++a_delta_fail_;
      }
    }
    // SW2: the pair's numbers (every new pair through the decision)
    if (sr.valid) {
      ++sw2_.pairs;
      if (quest_sw2::SpanUnshown(have_prev, prev.id, last_shown_before)) ++sw2_.span_unshown;
      if (a_dec_.delta && a_delta_.ok) {
        sw2_.dp_m.Add(quest_sw2::DeltaMetres(a_delta_));
        sw2_.da_deg.Add(quest_sw2::DeltaDegrees(a_delta_));
      }
      sw2_pair_valid_ = cur.pose.valid;
      sw2_pair_pos_ = cur.pose.position_valid;
      for (int i = 0; i < 4; ++i) sw2_pair_q_[i] = cur.pose.q[i];
      for (int i = 0; i < 3; ++i) sw2_pair_p_[i] = cur.pose.p[i];
      if (desc.ok) {
        sw2_.near_m = desc.near_m;
        sw2_.far_m = desc.far_m;
      }
    }
    if (!a_dec_.write) return;
    // The slot's depth view in its set (a new view invalidates the recorded buffers that bind the set).
    if (a_set_view_[index] != view) {
      if (a_set_view_[index] && !AppswP2DropPrerec()) {  // (a record unproven - no pass this pair)
        a_dec_.write = false;
        a_dec_.skip_bit = true;  // (as a failed prerec below: no MV / depth of this colour)
        return;
      }
      VkDescriptorImageInfo image{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
      w.dstSet = a_sets_[index];
      w.dstBinding = 0;
      w.descriptorCount = 1;
      w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      w.pImageInfo = &image;
      afn_.UpdateDescriptorSets(s.device, 1, &w, 0, nullptr);
      a_set_view_[index] = view;
    }
    // The UBO: per eye R / R_sky (identity for the zero-MV writes) and the eye window's NDC scale.
    AppswUbo ubo{};
    M29Rect color[2], mv_rect[2];
    double sx[2] = {1, 1}, sy[2] = {1, 1};
    // SW2 mvcam 1: the MV against the previous pair's app space with THIS pair's head (the head part removed)
    AppswRec prev_mv = prev;
    if (sw2_ab_.mvcam == quest_sw2::kCamNoHead && have_prev && !quest_sw2::HeadFreePrev(prev, cur, &prev_mv)) {
      prev_mv = prev;
      ++sw2_.headfree_fail;
    }
    const bool sw2_zero = sw2_ab_.mvcam == quest_sw2::kCamZero;
    AppswM4 R0 = AppswIdentity(), Rs0 = AppswIdentity();  // (eye 0, the probe)
    for (int eye = 0; eye < 2; ++eye) {
      color[eye] = {0, 0, int32_t(swapchain_width_), int32_t(swapchain_height_)};
      float window[4];
      if (EyeWindow(eye, window)) AppswWindowRect(window, swapchain_width_, swapchain_height_, &color[eye]);
      AppswWindowScale(color[eye], swapchain_width_, swapchain_height_, cfg.mvscale, &sx[eye], &sy[eye]);
      mv_rect[eye] = M29MvRect(0, color[eye], swapchain_width_, swapchain_height_, m29_mv_w_, m29_mv_h_);
      AppswM4 R = AppswIdentity(), Rs = AppswIdentity();
      if (!a_dec_.zero_mv && !sw2_zero && !AppswReprojection(cur, prev_mv, eye, &R, &Rs)) {
        R = Rs = AppswIdentity();
        ++a_reproj_fail_;
      }
      if (eye == 0) {
        R0 = R;
        Rs0 = Rs;
      }
      // (SW2 mvsign: x, y of the MV through the window scale; z keeps the depth mode's sign)
      AppswUboEye(ubo, eye, R, Rs, sx[eye] * sw2_ab_.mvsign, sy[eye] * sw2_ab_.mvsign);
    }
    // (SW2 mvcam 1 / 2: camera-only A/B, no actor blocks)
    const uint32_t act_blocks =
        (a_dec_.zero_mv || sw2_ab_.mvcam != quest_sw2::kCamFull) ? 0u : AppswActorBlocks(cur, prev, ubo);
    if (!a_dec_.zero_mv && desc.ok) {  // SW2 probe: the centre MV of eye 0 at the sky and at 5 m, px of its window
      AppswMvParams mp;
      mp.mvy = cfg.mvy;
      mp.depth_mode = cfg.depth;
      mp.sx = sx[0] * sw2_ab_.mvsign;
      mp.sy = sy[0] * sw2_ab_.mvsign;
      const double w_px = color[0].w, h_px = color[0].h;
      sw2_.mv_sky_px.Add(quest_sw2::CentreMvPx(R0, Rs0, 0.0, mp, w_px, h_px));
      sw2_.mv_5m_px.Add(quest_sw2::CentreMvPx(R0, Rs0, quest_sw2::ReverseZAt(5.0, desc.near_m, desc.far_m), mp,
                                              w_px, h_px));
    }
    ubo.params[0] = float(cfg.mvy);
    ubo.params[1] = float(cfg.depth);
    ubo.params[2] = 0.0f;  // sky: the cleared reverse-Z depth 0
    std::memcpy(static_cast<uint8_t*>(a_ubo_map_) + AppswUboOffset(index), &ubo, sizeof(ubo));  // (slot region)
    a_next_qbase_ = AppswQueryBase(index);
    a_act_q_[a_next_qbase_ / 2] = act_blocks;
    a_cast_q_[a_next_qbase_ / 2] = act_blocks ? a_cast_parts_ : 0;
    const M29Sc& mv = m29_sets_[0].mv[0];
    const M29Sc& dp = m29_sets_[0].depth[0];
    // APPSW_WIN (debug.gta4.xr_appsw_win >= 1): the renderArea per eye = the rect the runtime reads for this pair's
    // colour windows (mv_rect) + guard, sticky; whole while a guard miss holds. Off: nullptr = today.
    XrwRect win_area[2] = {};
    const XrwRect* area = nullptr;
    if (a_win_mode_ != kAppswWinOff) [[unlikely]] {
      const XrwRect need[2] = {AppswWinFromMv(mv_rect[0]), AppswWinFromMv(mv_rect[1])};
      AppswWinMvPlan(a_win_mode_, need, a_win_guard_.Whole(M29MonoNs()), m29_mv_w_, m29_mv_h_, a_win_sticky_, win_area);
      area = win_area;
    }
    const VkCommandBuffer cb = AppswP2Prerec(index, mv.chain.index, dp.chain.index, area,
                                             area && AppswWinSentinels(a_win_mode_));
    if (!cb) {
      ++a_write_fail_;
      a_dec_.write = false;
      a_dec_.skip_bit = true;
      return;
    }
    commands[(*count)++] = cb;
    a_write_pending_ = true;
    if (area) [[unlikely]] {  // APPSW_WIN: A / B of this write, committed when its images are released
      a_win_guard_.Plan(win_area, win_b);
      a_win_mv_area_.Add(win_area, m29_mv_w_, m29_mv_h_);
      if (!(win_area[0] == a_win_prev_area_[0]) || !(win_area[1] == a_win_prev_area_[1])) ++a_win_area_changes_;
      a_win_prev_area_[0] = win_area[0];
      a_win_prev_area_[1] = win_area[1];
    }
    if (desc.ok) {
      const quest_sw2::DepthPlanes planes = quest_sw2::Planes(desc, sw2_ab_.far != 0);  // (SW2 far: RDR1 FAR DEPTH)
      a_nearZ_ = planes.nearZ;
      a_farZ_ = planes.farZ;
      sw2_.nearZ = planes.nearZ;
      sw2_.farZ = planes.farZ;
    }
    // a capture is written only for a complete pair (ok + its N-1 = the armed colour); other pairs re-arm after
    // the fence (AppswP2CaptureTake) and record no MV readback.
    if (capture && AppswCaptureComplete(a_dec_, have_prev, prev.id, AppswP2ArmedValid() ? a_cap_.armed_id : 0)) {
      a_cap_.complete = true;
      a_cap_.cur = cur;
      a_cap_.prev = prev;
      a_cap_.have_prev = have_prev;
      a_cap_.prev_ipd_filled = have_prev && !(prev.depth & kAppswDepthNoted);
      a_cap_.last_shown_before = last_shown_before;
      a_cap_.dec = a_dec_;
      a_cap_.delta = a_delta_;
      a_cap_.desc = desc;
      a_cap_.ubo = ubo;
      for (int eye = 0; eye < 2; ++eye) {
        a_cap_.color[eye] = color[eye];
        a_cap_.mv_rect[eye] = mv_rect[eye];
        a_cap_.sx[eye] = sx[eye];
        a_cap_.sy[eye] = sy[eye];
      }
      if (VkCommandBuffer c = AppswP2CaptureRecord(index, mv.images[mv.chain.index], dp.images[dp.chain.index]))
        commands[(*count)++] = c;
    }
  }

  // SubmitCopy, after its submit and the colour release: the MV / depth images go back to the runtime.
  void AppswP2AfterSubmit(bool submitted) {
    if (submitted && a_shown_next_id_) a_last_shown_id_ = a_shown_next_id_;  // an accepted frame only
    a_shown_next_id_ = 0;
    a_wrote_frame_ = false;
    if (!a_write_pending_) return;
    a_write_pending_ = false;
    Xr& x = X();
    M29Set& st = m29_sets_[0];
    for (M29Sc* sc : {&st.mv[0], &st.depth[0]}) {
      XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
      if (sc->chain.Release()) x.ReleaseSwapchainImage(sc->swapchain, &release);
    }
    if (a_win_mode_ != kAppswWinOff) [[unlikely]] a_win_guard_.Released();  // APPSW_WIN: the runtime's images now
    m29_last_set_ = 0;
    ++m29_written_;
    if (submitted) {
      a_gpu_pending_ = true;
      a_gpu_qbase_ = a_next_qbase_;  // 0 unless the latch is on
      a_submit_ns_ = M29MonoNs();
      a_wrote_frame_ = true;
      ++a_writes_;
      ++m29_writes_;
      a_write_fail_total_ = 0;
    } else {
      ++a_write_fail_;
      a_dec_.skip_bit = true;  // the released images hold nothing valid
      if (++a_write_fail_total_ >= 3 && !a_trip_.tripped) {
        a_trip_.Set("3 XR-2 submits with the MV pass failed");
        AppswP2Trip();
      }
    }
    a_cap_.pending = a_cap_.recorded && submitted;
    a_cap_.recorded = false;
  }

  // ---- SW2 (xr_sw2_logic.h): the hot A/B switches, the shown frame's numbers, the 5 s line ----
  void Sw2Tick() {
    const int64_t now = M29MonoNs();
    if (now < sw2_read_ns_) return;
    sw2_read_ns_ = now + 1000000000;
    char texts[quest_sw2::kPropCount][PROP_VALUE_MAX] = {};
    const char* ptr[quest_sw2::kPropCount];
    for (int i = 0; i < quest_sw2::kPropCount; ++i) {
      __system_property_get(quest_sw2::PropName(i), texts[i]);
      ptr[i] = texts[i];
    }
    const quest_sw2::Ab ab = quest_sw2::ParseAb(ptr);
    if (ab != sw2_ab_ || !sw2_logged_) {
      char t[512];
      quest_sw2::FormatAb(t, sizeof(t), quest_sw2::Effective(AppswL().cfg, ab), ab);
      QLOG(ANDROID_LOG_WARN, "appsw sw2: %s%s", t, ab.refused ? " - refused props count as empty" : "");
      sw2_logged_ = true;
    }
    sw2_ab_ = ab;
  }
  // Frame, before M29ChainViews (P2 live, row ON): the shown pose's age (PDT - its display time) and, on a new pair,
  // the layer pose against the pose of the record its MV / delta came from.
  void Sw2NoteFrame(XrTime pdt, const HeadPose& shown, bool new_image) {
    ++swb_.xr_frames;  // SWB: every XR frame with a projection layer, AppSW live or not
    if (new_image) ++swb_.shown_new;
    if (!appsw_p2_ || !sw_gate_ || !shown.valid || shown.display_time <= 0) {
      swb_shake_.Break();  // SWB: the shake history is AppSW-live only
      return;
    }
    swb_shake_.Note(int64_t(pdt), shown.display_time, new_image);
    const double age_ms = double(int64_t(pdt) - shown.display_time) * 1e-6;
    if (age_ms > -500.0 && age_ms < 1000.0) (new_image ? sw2_.age_new_ms : sw2_.age_rep_ms).Add(age_ms);
    ++(new_image ? sw2_.news : sw2_.repeats);
    if (!new_image || !sw2_pair_valid_) return;
    sw2_pair_valid_ = false;
    const double q[4] = {shown.orientation[0], shown.orientation[1], shown.orientation[2], shown.orientation[3]};
    sw2_.posemis_deg.Add(quest_sw2::QuatAngleDeg(q, sw2_pair_q_));
    if (sw2_pair_pos_) {
      const double dx = shown.position[0] - sw2_pair_p_[0], dy = shown.position[1] - sw2_pair_p_[1],
                   dz = shown.position[2] - sw2_pair_p_[2];
      sw2_.posemis_cm.Add(100.0 * std::sqrt(dx * dx + dy * dy + dz * dz));
    }
  }
  void Sw2Report(double seconds, const quest_swb::PassUs& passes) {
    if (sw2_.pairs || sw2_.news || sw2_.repeats) {
      char line[2048];
      quest_sw2::FormatLine(line, sizeof(line), sw2_, quest_sw2::Effective(AppswL().cfg, sw2_ab_), sw2_ab_);
      QLOG(ANDROID_LOG_WARN, "appsw sw2: %s", line);
      if (a_ride_pairs_) QLOG(ANDROID_LOG_WARN, "appsw vehicle base %u", a_ride_pairs_);
      if (a_ride_continuous_) QLOG(ANDROID_LOG_WARN, "appsw vehicle continuous %u", a_ride_continuous_);
      a_ride_pairs_ = a_ride_continuous_ = 0;
    }
    sw2_.Reset();
    // SWB: the budget (always, AppSW live or off: the OFF arm is the reference) and the shake (live frames only)
    const uint64_t presents = g_pace_presents.load(std::memory_order_relaxed);
    const uint32_t rendered = swb_presents_have_ ? uint32_t(presents - swb_presents_) : 0u;
    swb_presents_ = presents;
    swb_presents_have_ = true;
    if (swb_.xr_frames) {
      char line[1024];
      quest_swb::FormatBudget(line, sizeof(line), swb_, passes, rendered, seconds, appsw_p2_ && sw_gate_);
      QLOG(ANDROID_LOG_WARN, "appsw budget: %s", line);
    }
    if (swb_shake_.frames) {
      char line[1024];
      quest_swb::FormatShake(line, sizeof(line), swb_shake_, seconds);
      QLOG(ANDROID_LOG_WARN, "appsw shake: %s", line);
    }
    swb_.Reset();
    swb_shake_.ResetWindow();
  }

  // ---- M29ChainViews, mode 2 (true: handled) ----
  bool AppswP2ChainViews(XrCompositionLayerProjectionView views[2], bool new_image) {
    if (!appsw_p2_) return false;
    AppswDecision dec;
    if (new_image && a_have_dec_) {
      dec = a_dec_;
    } else {
      AppswDecideIn in;
      in.skip_mode = m29_skip_mode_;
      in.new_pair = false;
      in.menu = menu::Visible();
      dec = AppswP2Decide(in);
      if (new_image) ++a_nohook_;
    }
    const bool new_pair = new_image && a_have_dec_;
    a_have_dec_ = false;
    const int64_t now = M29MonoNs();
    if (now >= a_guard_read_ns_) {  // the guard + withdraw props, 1 Hz
      a_guard_read_ns_ = now + 1000000000;
      char text[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.xr_appsw_guard", text);
      const bool on = AppswGuardOn(text);  // RDR1: off unless the prop is a non-zero integer
      if (on != a_guard_on_) {
        a_guard_.reset();
        QLOG(ANDROID_LOG_WARN, "appsw guard: %s (debug.gta4.xr_appsw_guard '%s')", on ? "on" : "off", text);
      }
      a_guard_on_ = on;
      char wtext[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.xr_appsw_withdraw", wtext);
      const int w = quest_swl::ParseWithdraw(wtext);
      if (w != a_withdraw_ || !a_withdraw_logged_) {
        a_withdraw_logged_ = true;
        QLOG(ANDROID_LOG_WARN, "appsw withdraw: %s (debug.gta4.xr_appsw_withdraw '%s'; menu detach %d, stale detach %d, "
             "producer stops while withheld %d, FRAME_SKIP hold %d)", quest_swl::WithdrawName(w), wtext,
             int(quest_swl::MenuDetaches(w)), int(quest_swl::StaleDetaches(w)), int(w != quest_swl::kWithdrawM50),
             int(w == quest_swl::kWithdrawKeep));
      }
      a_withdraw_ = w;
    }
    // (the new pair's reason is kept through repeats inside AppswAttach)
    // vr-sw-live withdraw (xr_sw_live_logic.h): RDR1 keeps the info with its menu open and through re-submits; only the
    // arm detaches on the menu / after 1 s without a write.
    bool attached = a_attach_.Update(now, a_wrote_frame_, new_pair ? dec.reason : -1,
                                     quest_swl::MenuDetaches(a_withdraw_) && dec.reason == kAppswMenu,
                                     quest_swl::StaleDetaches(a_withdraw_));
    {  // Cadence guard (RDR1 XrHarness.cpp: chain = !overBudget(now); ... if (chain) noteCadence)
      bool tripped = false, withheld = false;
      attached = AppswGuardStep(a_guard_, a_guard_on_, attached, xr_frame_stale_, xr_frame_half_, uint64_t(now),
                                &tripped, &withheld);
      if (withheld) ++a_guard_frames_;
      if (tripped) {
        QLOG(ANDROID_LOG_WARN,
             "appsw guard: more than %u re-submits of the last %u half-rate XR frames -> space-warp info suspended %.0f s "
             "(trips %llu, counted %llu, withheld %u frames so far; withdraw %s): %s",
             AppswCadenceGuard::maxRepeats, AppswCadenceGuard::window, double(a_guard_.lastSuspendNs) * 1e-9,
             (unsigned long long)a_guard_.trips, (unsigned long long)a_guard_.counted, a_guard_frames_,
             quest_swl::WithdrawName(a_withdraw_),
             a_withdraw_ == quest_swl::kWithdrawKeep ? "FRAME_SKIP hold, producer stopped"
             : a_withdraw_ == quest_swl::kWithdrawM50 ? "the runtime returns to 72 Hz"
                                                      : "the runtime returns to 72 Hz, producer stopped");
      }
    }
    a_wrote_frame_ = false;
    ++a_reason_[dec.reason];
    if (!attached || m29_last_set_ < 0) {
      ++a_detached_;
      if (new_pair) a_cap_.chain_n = 0;  // (no info this frame: the sidecar gets no chain rects)
      if (quest_swl::InfoPlan(a_withdraw_, false, m29_info_valid_) == quest_swl::kInfoHold && M29HoldInfo(views) &&
          a_win_mode_ != kAppswWinOff) [[unlikely]]
        AppswWinCheckChain(true);  // APPSW_WIN: a hold reads the last info's rects from the last released images
      return true;
    }
    const M29Set& st = m29_sets_[0];
    for (int eye = 0; eye < 2; ++eye) {
      XrCompositionLayerSpaceWarpInfoFB& info = m29_info_[eye];
      info = XrCompositionLayerSpaceWarpInfoFB{XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB};
      info.layerFlags = dec.skip_bit ? XR_COMPOSITION_LAYER_SPACE_WARP_INFO_FRAME_SKIP_BIT_FB : 0;
      const XrRect2Di& c = views[eye].subImage.imageRect;
      const M29Rect color{c.offset.x, c.offset.y, c.extent.width, c.extent.height};
      const M29Rect mv = M29MvRect(0, color, swapchain_width_, swapchain_height_, m29_mv_w_, m29_mv_h_);
      info.motionVectorSubImage.swapchain = st.mv[0].swapchain;
      info.motionVectorSubImage.imageArrayIndex = uint32_t(eye);
      info.motionVectorSubImage.imageRect = {{mv.x, mv.y}, {mv.w, mv.h}};
      info.depthSubImage.swapchain = st.depth[0].swapchain;
      info.depthSubImage.imageArrayIndex = uint32_t(eye);
      info.depthSubImage.imageRect = info.motionVectorSubImage.imageRect;
      const bool delta = dec.delta && a_delta_.ok;
      info.appSpaceDeltaPose.orientation = {delta ? float(a_delta_.q[0]) : 0.0f, delta ? float(a_delta_.q[1]) : 0.0f,
                                            delta ? float(a_delta_.q[2]) : 0.0f, delta ? float(a_delta_.q[3]) : 1.0f};
      info.appSpaceDeltaPose.position = {delta ? float(a_delta_.t[0]) : 0.0f, delta ? float(a_delta_.t[1]) : 0.0f,
                                         delta ? float(a_delta_.t[2]) : 0.0f};
      info.minDepth = 0.0f;
      info.maxDepth = 1.0f;
      info.nearZ = a_nearZ_;
      info.farZ = a_farZ_;
      views[eye].next = &info;
    }
    ++m29_info_frames_;
    m29_chained_this_frame_ = 1;
    m29_info_valid_ = true;  // (vr-sw-live withdraw: KEEP may hold this info)
    if (a_win_mode_ != kAppswWinOff) [[unlikely]] AppswWinCheckChain(false);  // APPSW_WIN: the HOLD rule
    m29_chain_skip_ = dec.skip_bit;  // POSECHECK
    if (dec.skip_bit) ++a_skip_[dec.reason];
    if (new_pair && a_cap_.chain_n) AppswP2CaptureChainRects(views, dec);
    return true;
  }
  // APPSW_WIN: the MV / depth rects of this frame's info (m29_info_, just built or held) against the areas of the last
  // released images; a miss logs its first case and starts the whole writes (shared with the recorder through
  // g_appsw_win_whole_until_ns; not in neg mode).
  void AppswWinCheckChain(bool is_hold) {
    XrwRect r[2];
    for (int eye = 0; eye < 2; ++eye) {
      const XrRect2Di& m = m29_info_[eye].motionVectorSubImage.imageRect;
      const XrRect2Di& d = m29_info_[eye].depthSubImage.imageRect;
      r[eye] = AppswWinInfoRect(m.offset.x, m.offset.y, uint32_t(m.extent.width), uint32_t(m.extent.height), d.offset.x,
                                d.offset.y, uint32_t(d.extent.width), uint32_t(d.extent.height));
    }
    const bool was_logged = a_win_guard_.miss_logged;
    if (!a_win_guard_.Check(r, is_hold, M29MonoNs(), a_win_mode_, m29_mv_w_, m29_mv_h_)) {
      g_appsw_win_whole_until_ns.store(a_win_guard_.whole_until_ns, std::memory_order_relaxed);
      if (!was_logged && a_win_guard_.miss_logged) {
        const XrwRect& q = a_win_guard_.miss_r;
        const XrwRect& A = a_win_guard_.miss_a;
        const XrwRect& B = a_win_guard_.miss_b;
        QLOG(ANDROID_LOG_WARN,
             "appsw win MISS: eye %d %s chain [%d %d %d %d] A [%d %d %d %d] B [%d %d %d %d] (%s)", a_win_guard_.miss_eye,
             is_hold ? "hold" : "attached", q.x0, q.y0, q.x1, q.y1, A.x0, A.y0, A.x1, A.y1, B.x0, B.y0, B.x1, B.y1,
             AppswWinNegative(a_win_mode_) ? "negative control: by design" : "whole writes 1 s");
      }
    }
  }
  // the rects the runtime really gets (the layer's colour subImage and the info's MV / depth subImage of this frame)
  // go into the sidecar of the capture of this pair, so the oracle checks the plumbing (sx = swapchain_w / rect_w,
  // MV rect = M29MvRect(colour rect)) and not only the formula.
  void AppswP2CaptureChainRects(const XrCompositionLayerProjectionView views[2], const AppswDecision& dec) {
    const uint32_t n = a_cap_.chain_n;
    a_cap_.chain_n = 0;
    const std::string side = S().files_dir + "/xr_capture_p2_" + std::to_string(n) + ".txt";
    FILE* f = std::fopen(side.c_str(), "ab");
    if (!f) return;
    for (int eye = 0; eye < 2; ++eye) {
      const XrRect2Di& c = views[eye].subImage.imageRect;
      const XrRect2Di& m = m29_info_[eye].motionVectorSubImage.imageRect;
      const XrRect2Di& d = m29_info_[eye].depthSubImage.imageRect;
      std::fprintf(f, "chain_color_rect_%d %d %d %d %d\nchain_mv_rect_%d %d %d %d %d\nchain_depth_rect_%d %d %d %d %d\n",
                   eye, c.offset.x, c.offset.y, c.extent.width, c.extent.height, eye, m.offset.x, m.offset.y,
                   m.extent.width, m.extent.height, eye, d.offset.x, d.offset.y, d.extent.width, d.extent.height);
    }
    std::fprintf(f, "chain_reason %s\nchain_skip_bit %d\nchain_frame 1\n", AppswReasonName(dec.reason),
                 int(dec.skip_bit));
    std::fclose(f);
  }

  // ---- actor / vehicle rigid motion blocks (xr_appsw_actors_logic.h) ----
  // 1 Hz (per new pair while P2 is live): debug.gta4.xr_appsw_actors (SwProp: ON RDR1 live with the prop empty = "1").
  void AppswActorsTick() {
    const int64_t now = M29MonoNs();
    if (now < a_act_read_ns_) return;
    a_act_read_ns_ = now + 1000000000;
    char text[PROP_VALUE_MAX] = {};
    SwProp("debug.gta4.xr_appsw_actors", quest_sw::kActors, text);
    const bool want = quest_actors::ParseActors(text);
    const bool fifo = g_cam_fifo.load(std::memory_order_relaxed) != 0;
    const bool on = want && fifo && appsw_p2_ && !a_act_trip_.tripped;
    if (on != a_act_on_) {
      QLOG(ANDROID_LOG_WARN, "appsw actors: %s (debug.gta4.xr_appsw_actors '%s'%s, camera fifo %s%s)",
           on ? "ON" : "off", text, SwRdr1Live() ? ", SPACEWARP ON RDR1" : "", fifo ? "on" : "OFF (needed)",
           a_act_trip_.tripped ? ", tripped" : "");
      if (on) {
        for (uint32_t& q : a_act_q_) q = 0;
        for (uint32_t& q : a_cast_q_) q = 0;
      }
    }
    a_act_on_ = on;
    g_appsw_actors.store(on, std::memory_order_relaxed);
  }
  // The UBO's actor blocks of the pair cur (N) vs prev (N-1): both sets by the records' camera FIFO seqs. Returns the
  // blocks of both eyes (0: off / no sets / nothing moved: the camera vectors exactly).
  uint32_t AppswActorBlocks(const AppswRec& cur, const AppswRec& prev, AppswUbo& ubo) {
    ubo.actor_n[0] = ubo.actor_n[1] = ubo.actor_n[2] = ubo.actor_n[3] = 0.0f;
    a_cast_parts_ = 0;
    if (!a_act_on_) return 0;
    ++a_act_pairs_;
    static quest_actors::ActorSet scur, sprev;  // (XR thread only; ~2.4 KB each, kept off the stack)
    if (!cur.Scene() || !prev.Scene() || !ActorSetOf(cur.cam_seq, &scur) || !ActorSetOf(prev.cam_seq, &sprev)) {
      ++a_act_noset_;
      return 0;
    }
    const AppswM4 rc = AppswRelClip(cur.P, cur.vi), rp = AppswRelClip(prev.P, prev.vi);
    // PLAYER RIG (xr_appsw_actors_logic.h RigIn): the player's body rides the tracking space, as RDR1's synthetic
    // player actor. rig = W(N-1) * inverse(W(N)); debug.gta4.xr_appsw_rig 0 = the old root box (read once).
    static const bool rig_prop = [] {
      char v[PROP_VALUE_MAX] = {};
      return !(__system_property_get("debug.gta4.xr_appsw_rig", v) == 1 && v[0] == '0');
    }();
    quest_actors::RigIn rig;
    if (rig_prop) {
      const AppswM4 wp = AppswWorldFromLocal(prev), wc = AppswWorldFromLocal(cur);
      AppswM4 inv{};
      if (AppswInvert(wc, inv)) {
        rig.rig = AppswMul(wp, inv);
        rig.on = true;
        for (double v : rig.rig) rig.on = rig.on && std::isfinite(v);
      }
    }
    uint32_t total = 0;
    if (a_cast_trip_.tripped) {
      quest_actors::CastToBoxes(&scur);
      quest_actors::CastToBoxes(&sprev);
    }
    double cc[2][3], cp[2][3];
    for (int eye = 0; eye < 2; ++eye) {
      AppswEyePos(cur.vi, cur.ipd, eye, cc[eye]);
      AppswEyePos(prev.vi, prev.ipd, eye, cp[eye]);
    }
    if (scur.cast_count) {
      const uint32_t parts = a_cast_st_.parts;
      const uint32_t n = quest_actors::BuildCast(rc, cc, rp, cp, scur, sprev, &ubo.cast, &a_cast_st_);
      ubo.actor_n[2] = float(n);
      a_cast_parts_ = a_cast_st_.parts - parts;
      total += n;
      if (n) ++a_cast_pairs_;
    }
    for (int eye = 0; eye < 2; ++eye) {
      const uint32_t n = quest_actors::BuildBlock(rc, cc[eye], rp, cp[eye], scur, sprev, ubo.actors[eye],
                                                  quest_actors::kMaxGpu, &a_act_st_, eye == 0, &rig);
      ubo.actor_n[eye] = float(n);
      total += n;
    }
    if (total) ++a_act_blocked_;
    a_act_blocks_ += total;
    return total;
  }
  // The 5 s line (next to "appsw p2 delta").
  void AppswActorsReport() {
    if (!a_act_on_ && !a_act_trip_n_ && !a_act_pairs_) return;
    AppswActorRing& r = ActorRing();
    uint32_t sets, noseq, sum, mx, scans, us_max;
    uint64_t us_sum;
    quest_actors::ScanStats sc;
    {
      std::lock_guard<std::mutex> lock(r.m);
      sets = r.sets;
      noseq = r.noseq;
      sum = r.actors_sum;
      mx = r.actors_max;
      sc = r.scan;
      scans = r.scans;
      us_sum = r.us_sum;
      us_max = r.us_max;
      r.sets = r.noseq = r.actors_sum = r.actors_max = r.scans = r.us_max = 0;
      r.us_sum = 0;
      r.scan = quest_actors::ScanStats{};
    }
    char res[300];
    int o = 0;
    for (int k = 0; k < quest_actors::kResultCount && o < int(sizeof(res)) - 1; ++k)
      o += std::snprintf(res + o, sizeof(res) - size_t(o), "%s%s %u", k ? " " : "", quest_actors::ResultName(k),
                         a_act_st_.result[k]);
    char g[200];
    M29FormatPct(g, sizeof(g), "gpu_us(with actors)", a_act_gpu_us_);
    QLOG(ANDROID_LOG_WARN,
         "appsw actors: %s; scans %u (noseq %u) actors avg %.1f max %u (veh %u ped %u in_veh %u far %u bad_matrix %u "
         "bad_pool %u box_fallback %u dropped %u; scan us avg %.0f max %u); pairs %u with blocks %u blocks %u noset %u; eye0 %s; max_step %.2f m; "
         "%s; trips %u; rig %u rig_still %u",
         a_act_on_ ? "ON" : "off", sets, noseq, sets ? double(sum) / sets : 0.0, mx, sc.vehicles, sc.peds,
         sc.in_vehicle, sc.far, sc.bad_matrix, sc.bad_pool, sc.box_fallback, sc.dropped,
         scans ? double(us_sum) / scans : 0.0, us_max, a_act_pairs_, a_act_blocked_,
         a_act_blocks_, a_act_noset_, res, a_act_st_.max_step_m, g, a_act_trip_n_, a_act_st_.rig, a_act_st_.rig_still);
    if (sc.cast_scans || a_cast_pairs_ || a_scene_cuts_ || a_scene_cuts_only_) {
      const quest_actors::CastStats& c = a_cast_st_;
      const double n = sc.cast_scans ? sc.cast_scans : 1;
      M29FormatPct(g, sizeof(g), "gpu_us(with parts)", a_cast_gpu_us_);
      QLOG(ANDROID_LOG_WARN,
           "appsw cast: cutscene scans %u, per scan: drawn %.1f = peds by bones %.1f + peds by box %.1f + props %.1f + "
           "no matrix %.1f + far %.1f, not drawn %.1f, pool entities hidden %.1f; pairs with parts %u, peds: written %u "
           "(parts %u) still %u no_prev %u jump %u offscreen %u math %u, max_step %.3f m; scene cuts %u (+%u only by "
           "the title); %s; %s",
           sc.cast_scans, sc.cast / n, sc.cast_peds / n, sc.cast_box / n, sc.cast_props / n, sc.cast_bad / n,
           sc.cast_far / n, sc.cast_hidden / n, sc.hidden / n, a_cast_pairs_, c.result[quest_actors::kCastWritten],
           c.parts, c.result[quest_actors::kCastStill], c.result[quest_actors::kCastNoPrev],
           c.result[quest_actors::kCastJump], c.result[quest_actors::kCastOffscreen],
           c.result[quest_actors::kCastMath], c.max_step_m, a_scene_cuts_, a_scene_cuts_only_, g,
           a_cast_trip_.tripped ? "TRIPPED: boxes" : "parts on");
      a_cast_st_ = quest_actors::CastStats{};
      a_cast_pairs_ = a_scene_cuts_ = a_scene_cuts_only_ = 0;
      a_cast_gpu_us_.Reset();
    }
    a_act_st_ = quest_actors::BlockStats{};
    a_act_pairs_ = a_act_blocked_ = a_act_blocks_ = a_act_noset_ = 0;
    a_act_gpu_us_.Reset();
  }

  // ---- trips ----
  // P2 leaves for the session: the XR thread runs the P0 mode-1 probe from now on, with the P0 probe's skip default 1
  // unless xr_appsw_skip was given, and the tail's arm reads p2-tripped / p2-refused (AppswP2ArmName), so a degraded
  // w2 is never read as w1.
  void AppswP2Fallback() {
    appsw_p2_ = false;
    a_act_on_ = false;
    g_appsw_actors.store(false, std::memory_order_relaxed);  // No scan without the pass
    g_appsw_p2.store(false, std::memory_order_relaxed);
    g_appsw_rec.store(false, std::memory_order_relaxed);
    a_fallback_ = true;
    m29_skip_mode_ = AppswFallbackSkip(M29L().appsw.skip_set, M29L().appsw.skip);
  }
  void AppswP2Trip() {
    QLOG(ANDROID_LOG_ERROR,
         "appsw p2 TRIPPED: %s; P2 off for the session (recorder downsample and MV pass stop), mode 1 probe (zero MV, "
         "far depth, skip %d) from now on",
         a_trip_.why, AppswFallbackSkip(M29L().appsw.skip_set, M29L().appsw.skip));
    AppswP2Fallback();
    AppswRetiredSweep(true);  // the small targets retire (freed by the tail's sweep after 2 s)
  }
  // The P0 probe's skip default after a fallback (xr_m29_presenter.inc's 1 Hz re-read of xr_appsw_skip).
  int AppswP2SkipDefault(int launch_default) const {
    return a_fallback_ ? AppswFallbackSkip(M29L().appsw.skip_set, M29L().appsw.skip) : launch_default;
  }
  const char* AppswP2ArmName(const char* arm) const {
    if (!AppswL().on || !a_fallback_) return arm;
    return a_trip_.tripped ? "p2-tripped" : "p2-refused";
  }
  void AppswP2CheckRecTrip() {
    const uint64_t ns = g_appsw_rec_trip_ns.exchange(0, std::memory_order_acquire);
    if (ns && appsw_p2_) {
      AppswShared& a = AppswS();
      char why[sizeof(a.rec_trip_why)];
      {
        std::lock_guard<std::mutex> lock(a.m);
        std::memcpy(why, a.rec_trip_why, sizeof(why));
      }
      why[sizeof(why) - 1] = 0;
      a_trip_.Set(why[0] ? why : "recorder downsample gpu");
      AppswP2Trip();
    }
  }
  // CopyToSwapchain waits fence_ without a limit, so a poll after the frame never saw a slow P2 submit. Right before
  // that wait (the next new pair) the XR thread waits at most until kFenceLimitNs after the P2 submit; still
  // pending: TRIPPED (the unbounded wait that follows is the old one; the trip stops the next passes, it cannot
  // shorten the one already on the GPU).
  void AppswP2FenceGate() {
    if (!appsw_p2_ || !a_gpu_pending_) return;
    State& s = S();
    const int64_t left = AppswTrip::kFenceLimitNs - (M29MonoNs() - a_submit_ns_);
    const VkResult r = s.vk.WaitForFences(s.device, 1, &fence_, VK_TRUE, uint64_t(std::max<int64_t>(left, 0)));
    if (r == VK_TIMEOUT && a_trip_.Fence(M29MonoNs() - a_submit_ns_)) AppswP2Trip();
  }
  // The last pass's timestamps once fence_ signalled (fence_signalled: the caller knows; else polled).
  void AppswP2Poll(bool fence_signalled) {
    if (!a_gpu_pending_) return;
    State& s = S();
    if (!fence_signalled && s.vk.GetFenceStatus(s.device, fence_) != VK_SUCCESS) {
      if (a_trip_.Fence(M29MonoNs() - a_submit_ns_)) AppswP2Trip();
      return;
    }
    a_gpu_pending_ = false;
    AppswP2ReadPass(a_gpu_qbase_);
  }
  // The timestamps of a finished pass (queries qbase / qbase + 1), its GPU trip.
  void AppswP2ReadPass(int qbase, uint64_t* c479 = nullptr) {
    State& s = S();
    if (!a_qp_) return;
    uint64_t ts[2] = {};
    if (afn_.GetQueryPoolResults(s.device, a_qp_, uint32_t(qbase), 2, sizeof(ts), ts, sizeof(uint64_t),
                                 VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
      ++a_gpu_lost_;
      return;
    }
    if (c479) { c479[0]=ts[0]; c479[1]=ts[1]; }
    const double ms = double((ts[1] - ts[0]) & a_tick_mask_) * a_tick_ns_ * 1e-6;
    a_gpu_us_.Add(ms * 1e3);
    const uint32_t act_blocks = a_act_q_[qbase / 2];
    a_act_q_[qbase / 2] = 0;
    if (act_blocks) a_act_gpu_us_.Add(ms * 1e3);
    const uint32_t cast_parts = a_cast_q_[qbase / 2];
    a_cast_q_[qbase / 2] = 0;
    if (cast_parts) a_cast_gpu_us_.Add(ms * 1e3);
    if (a_cast_trip_.Sample(ms, cast_parts)) {
      a_trip_.xr.over = 0;  // (the boxes get their chance first; far too slow still stops the vectors below)
      QLOG(ANDROID_LOG_ERROR,
           "appsw cast TRIPPED: MV pass %.2f ms with %u parts; one box per ped for the rest of the session", ms,
           cast_parts);
    }
    if (a_act_trip_.Sample(ms, cast_parts ? 0u : act_blocks)) {  // The actor blocks' own trip, before P2's
      a_act_on_ = false;
      g_appsw_actors.store(false, std::memory_order_relaxed);
      ++a_act_trip_n_;
      QLOG(ANDROID_LOG_ERROR,
           "appsw actors TRIPPED: MV pass %.2f ms with %u actor blocks (limit %.1f ms x %d / %.1f ms); actor vectors "
           "off for the session, camera vectors stay",
           ms, act_blocks, quest_actors::ActorGpuTrip::kTripMs, quest_actors::ActorGpuTrip::kTripConsecutive,
           quest_actors::ActorGpuTrip::kTripHardMs);
    }
    if (a_trip_.Gpu("xr mv pass", ms)) AppswP2Trip();
  }
  // ---- XR-2 latch (xr_inflight_presenter.inc): the pending pass lives in the copy's record ----
  // SubmitCopy, after AppswP2AfterSubmit: the pass's pending state moves to the record (a_gpu_pending_ stays false, so
  // AppswP2FenceGate / AppswP2Poll never look at fence_ while the latch is on).
  void AppswP2HandToRecord(bool* p2, int64_t* submit_ns, int* qbase) {
    *p2 = a_gpu_pending_;
    *submit_ns = a_submit_ns_;
    *qbase = a_gpu_qbase_;
    a_gpu_pending_ = false;
  }
  // A record whose pass is still pending: the fence trip of AppswP2Poll(false) / AppswP2FenceGate. true = tripped now.
  bool AppswP2RecordPending(int64_t submit_ns) {
    if (!appsw_p2_ || !a_trip_.Fence(M29MonoNs() - submit_ns)) return false;
    AppswP2Trip();
    return true;
  }
  // A record whose fence signalled: its pass's timestamps.
  void AppswP2RecordDone(int qbase) { AppswP2ReadPass(qbase); }
  // M29AfterEndFrame (inside its m29_appsw_ block).
  void AppswP2AfterEndFrame() {
    // P2 diagnostics D2 (xr_appsw_depth2.inc; debug.gta4.xr_appsw_depth2 1 only): the recorder's request flag, the
    // queued depth1 / depth2 files - also once P2 tripped (the queue still drains, the json comes).
    if (g_appsw_d2.load(std::memory_order_relaxed)) [[unlikely]] AppswDepth2Poll(appsw_p2_ && CaptureRequested());
    if (!appsw_p2_) return;
    AppswP2CheckRecTrip();
    if (appsw_p2_) AppswP2Poll(false);
  }

  // ---- capture (xr_capture_request on a written P2 pair) ----
  // The capture's Vulkan objects (nothing of them pending: callers after fence_ / DeviceWaitIdle, or a failed Ensure
  // before any use). A partial Ensure frees what it made, so the next capture never creates over live handles (and
  // never takes a buffer without its mapped memory as ready).
  void AppswP2CaptureFree() {
    State& s = S();
    Device& d = s.vk;
    for (VkImageView* views : {a_cap_.mv_views, a_cap_.depth_views})
      for (int i = 0; i < 2; ++i) {
        if (views[i]) m29vk_.DestroyImageView(s.device, views[i], nullptr);
        views[i] = VK_NULL_HANDLE;
      }
    if (a_cap_.mv) d.DestroyImage(s.device, a_cap_.mv, nullptr);
    if (a_cap_.depth) d.DestroyImage(s.device, a_cap_.depth, nullptr);
    if (a_cap_.mv_mem) d.FreeMemory(s.device, a_cap_.mv_mem, nullptr);
    if (a_cap_.depth_mem) d.FreeMemory(s.device, a_cap_.depth_mem, nullptr);
    if (a_cap_.buffer) d.DestroyBuffer(s.device, a_cap_.buffer, nullptr);
    if (a_cap_.buffer_mem) d.FreeMemory(s.device, a_cap_.buffer_mem, nullptr);  // (unmapped by the free)
    a_cap_.mv = a_cap_.depth = VK_NULL_HANDLE;
    a_cap_.mv_mem = a_cap_.depth_mem = a_cap_.buffer_mem = VK_NULL_HANDLE;
    a_cap_.buffer = VK_NULL_HANDLE;
    a_cap_.mapped = nullptr;
  }
  bool AppswP2CaptureEnsure() {
    if (a_cap_.buffer && a_cap_.mapped) return true;
    AppswP2CaptureFree();  // (nothing, or the leftovers of a failed attempt)
    State& s = S();
    Device& d = s.vk;
    const uint32_t w = m29_mv_w_, h = m29_mv_h_;
    const auto image = [&](VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage* out,
                            VkDeviceMemory* mem, VkImageView views[2]) {
      VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
      info.imageType = VK_IMAGE_TYPE_2D;
      info.format = format;
      info.extent = {w, h, 1};
      info.mipLevels = 1;
      info.arrayLayers = 2;
      info.samples = VK_SAMPLE_COUNT_1_BIT;
      info.tiling = VK_IMAGE_TILING_OPTIMAL;
      info.usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
      info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      if (d.CreateImage(s.device, &info, nullptr, out) != VK_SUCCESS) {
        *out = VK_NULL_HANDLE;
        return false;
      }
      VkMemoryRequirements req;
      d.GetImageMemoryRequirements(s.device, *out, &req);
      VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      alloc.allocationSize = req.size;
      alloc.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      if (alloc.memoryTypeIndex == UINT32_MAX) return false;
      if (d.AllocateMemory(s.device, &alloc, nullptr, mem) != VK_SUCCESS) {
        *mem = VK_NULL_HANDLE;
        return false;
      }
      if (d.BindImageMemory(s.device, *out, *mem, 0) != VK_SUCCESS) return false;
      for (uint32_t layer = 0; layer < 2; ++layer) {
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = *out;
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = format;
        v.subresourceRange = {aspect, 0, 1, layer, 1};
        if (m29vk_.CreateImageView(s.device, &v, nullptr, &views[layer]) != VK_SUCCESS) {
          views[layer] = VK_NULL_HANDLE;
          return false;
        }
      }
      return true;
    };
    const VkImageAspectFlags depth_aspect =
        VK_IMAGE_ASPECT_DEPTH_BIT | (a_stencil_ ? VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
    if (!image(VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
               &a_cap_.mv, &a_cap_.mv_mem, a_cap_.mv_views) ||
        !image(VkFormat(m29_depth_format_), VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depth_aspect, &a_cap_.depth,
               &a_cap_.depth_mem, a_cap_.depth_views)) {
      QLOG(ANDROID_LOG_ERROR, "appsw p2 capture: private targets failed");
      AppswP2CaptureFree();
      return false;
    }
    a_cap_.mv_bytes = VkDeviceSize(w) * h * 8 * 2;
    a_cap_.depth_bytes = VkDeviceSize(w) * h * 4 * 2;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = (a_cap_.mv_bytes + a_cap_.depth_bytes) * 2;  // private + (dumpxr) the real swapchain images
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (d.CreateBuffer(s.device, &info, nullptr, &a_cap_.buffer) != VK_SUCCESS) {
      a_cap_.buffer = VK_NULL_HANDLE;
      AppswP2CaptureFree();
      return false;
    }
    VkMemoryRequirements req;
    d.GetBufferMemoryRequirements(s.device, a_cap_.buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        d.AllocateMemory(s.device, &alloc, nullptr, &a_cap_.buffer_mem) != VK_SUCCESS) {
      a_cap_.buffer_mem = VK_NULL_HANDLE;
      QLOG(ANDROID_LOG_ERROR, "appsw p2 capture: readback buffer failed");
      AppswP2CaptureFree();
      return false;
    }
    if (d.BindBufferMemory(s.device, a_cap_.buffer, a_cap_.buffer_mem, 0) != VK_SUCCESS ||
        d.MapMemory(s.device, a_cap_.buffer_mem, 0, VK_WHOLE_SIZE, 0, &a_cap_.mapped) != VK_SUCCESS) {
      QLOG(ANDROID_LOG_ERROR, "appsw p2 capture: readback buffer failed");
      AppswP2CaptureFree();
      return false;
    }
    return true;
  }
  // The same pipeline / set / UBO into the private targets, both read back; dumpxr also copies the real images.
  VkCommandBuffer AppswP2CaptureRecord(int slot, VkImage sc_mv, VkImage sc_depth) {
    if (!AppswP2CaptureEnsure()) return VK_NULL_HANDLE;
    Device& d = S().vk;
    VkCommandBuffer cb = a_cap_cb_;
    d.ResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(cb, &begin);
    AppswP2Barriers(cb, a_cap_.mv, a_cap_.depth);
    AppswP2Draws(cb, slot, a_cap_.mv_views, a_cap_.depth_views);
    const VkImageAspectFlags all_depth =
        VK_IMAGE_ASPECT_DEPTH_BIT | (a_stencil_ ? VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
    const auto readback = [&](VkImage mv, VkImage depth, VkDeviceSize base, VkImageLayout mv_from,
                              VkImageLayout depth_from, bool restore) {
      VkImageMemoryBarrier to[2] = {
          ImageBarrier(mv, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, mv_from,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2),
          ImageBarrier(depth, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, depth_from,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2)};
      to[1].subresourceRange.aspectMask = all_depth;
      d.CmdPipelineBarrier(cb,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, to);
      VkBufferImageCopy r{};
      r.bufferOffset = base;
      r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2};
      r.imageExtent = {m29_mv_w_, m29_mv_h_, 1};
      d.CmdCopyImageToBuffer(cb, mv, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, a_cap_.buffer, 1, &r);
      r.bufferOffset = base + a_cap_.mv_bytes;
      r.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 2};
      d.CmdCopyImageToBuffer(cb, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, a_cap_.buffer, 1, &r);
      if (restore) {  // the real swapchain images go back to their attachment layouts
        VkImageMemoryBarrier back[2] = {
            ImageBarrier(mv, VK_ACCESS_TRANSFER_READ_BIT, 0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mv_from, 2),
            ImageBarrier(depth, VK_ACCESS_TRANSFER_READ_BIT, 0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_from, 2)};
        back[1].subresourceRange.aspectMask = all_depth;
        d.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr,
                             0, nullptr, 2, back);
      }
    };
    readback(a_cap_.mv, a_cap_.depth, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
             VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, false);
    a_cap_.xr = AppswL().cfg.dumpxr != 0;
    if (a_cap_.xr)
      readback(sc_mv, sc_depth, a_cap_.mv_bytes + a_cap_.depth_bytes, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true);
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    d.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0,
                         nullptr);
    if (d.EndCommandBuffer(cb) != VK_SUCCESS) return VK_NULL_HANDLE;
    a_cap_.recorded = true;
    return cb;
  }
  // ---- self-contained capture pairs ----
  // SubmitCopy's capture branch after the fence_ wait (the capture buffer holds this pair's colour): true = write this
  // capture (WriteCapture + AppswP2WriteCapture), as always when P2 is not live; with P2 live only a complete pair is
  // written, any other new pair arms its colour for the next one and counts against kAppswCaptureMaxSkips.
  bool AppswP2CaptureTake(bool right) {
    if (!appsw_p2_) return true;
    a_cap_.cur_right = right;  // (armed_right stays the armed pair's until WriteCapture used it)
    // P2 diagnostics D2 (debug.gta4.xr_appsw_depth2 1 only, else true): a complete pair whose frame was recorded
    // before the recorder saw the request has no dual depth - arm it instead, at most kAppswD2Defer times in a row
    // (then it is taken without: its json says so)
    if (a_cap_.pending && a_cap_.complete && !AppswDepth2Covers(a_cap_.cur.id) && a_cap_.d2_defer < kAppswD2Defer) {
      ++a_cap_.d2_defer;
      a_cap_.pending = false;
      AppswP2CaptureArm(right);
      return false;
    }
    if (a_cap_.pending && a_cap_.complete) {
      a_cap_.d2_defer = 0;
      return true;
    }
    a_cap_.pending = false;
    AppswP2CaptureArm(right);
    ++a_cap_skips_;
    if (++a_cap_.skipped >= kAppswCaptureMaxSkips) {
      QLOG(ANDROID_LOG_ERROR,
           "appsw p2 capture series: %u new pairs without a complete pair (ok, written, N-1 = the armed colour); "
           "request removed (%d captures still wanted)",
           a_cap_.skipped, g_appsw_capture_left);
      std::remove((S().files_dir + "/xr_capture_request").c_str());
      g_appsw_capture_left = -1;
      a_cap_.skipped = 0;
    }
    return false;
  }
  // SubmitCopy, before the copy is recorded: the capture buffer's size in ring images (P2 live: two halves of left +
  // right) and the offset of this pair's readback (the half the armed colour is not in). No request: nothing armed.
  uint32_t AppswP2CaptureImages() const { return appsw_p2_ ? 4u : 2u; }
  VkDeviceSize AppswP2CaptureBase(bool capture) {
    a_cap_.cur_base = 0;
    if (!capture) {
      a_cap_.armed_id = 0;
      return 0;
    }
    if (!appsw_p2_) return 0;
    const VkDeviceSize half = VkDeviceSize(ring_width_) * ring_height_ * 4 * 2;
    if (AppswP2ArmedValid() && a_cap_.armed_base == 0 && capture_buffer_size_ >= 2 * half) a_cap_.cur_base = half;
    return a_cap_.cur_base;
  }
  bool AppswP2ArmedValid() const {
    return a_cap_.armed_id && capture_mapped_ && a_cap_.armed_gen == capture_gen_ && a_cap_.armed_w == ring_width_ &&
           a_cap_.armed_h == ring_height_;
  }
  // This pair's colour (the capture buffer at cur_base: left, right after it) becomes the armed one - no copy.
  void AppswP2CaptureArm(bool right) {
    a_cap_.armed_id = 0;
    if (!capture_mapped_ || !a_cap_.seen_id || !ring_width_ || !ring_height_) return;
    a_cap_.armed_id = a_cap_.seen_id;
    a_cap_.armed_right = right;
    a_cap_.armed_base = a_cap_.cur_base;
    a_cap_.armed_gen = capture_gen_;
    a_cap_.armed_w = ring_width_;
    a_cap_.armed_h = ring_height_;
  }
  // The tail (every ~5 s): no request any more -> the series state goes.
  void AppswP2CaptureIdle() {
    if (!a_cap_.armed_id || CaptureRequested()) return;
    a_cap_.armed_id = 0;
    a_cap_.skipped = 0;
  }
  // SubmitCopy: the XR thread's stall of a capture-requested copy (fence wait + files), us.
  void AppswP2CaptureStall(double us) {
    if (appsw_p2_) a_cap_us_.Add(us);
  }
  void AppswP2WritePpm(const std::string& path, const uint8_t* rgba, uint32_t w, uint32_t h) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    std::vector<uint8_t> row(size_t(w) * 3);
    for (uint32_t y = 0; y < h; ++y) {
      const uint8_t* src = rgba + size_t(y) * w * 4;
      for (uint32_t x = 0; x < w; ++x)
        for (int c = 0; c < 3; ++c) row[size_t(x) * 3 + c] = src[size_t(x) * 4 + c];
      std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
  }

  // SubmitCopy's capture branch, after the fence_ wait and WriteCapture (n = its capture number): the PFMs + sidecar.
  void AppswP2WriteCapture(uint32_t n) {
    if (!a_cap_.pending) return;
    a_cap_.pending = false;
    a_cap_.chain_n = n;  // this frame's ChainViews appends the runtime's rects (AppswP2CaptureChainRects)
    ++a_caps_;
    const std::string dir = S().files_dir;
    // N-1's colour (armed by the previous new pair) as xr_capture_prev_N[_right].ppm: an own-MV pair per file
    a_cap_.prev_color_id = 0;
    if (a_cap_.complete && AppswP2ArmedValid() && a_cap_.armed_id == a_cap_.prev.id &&
        a_cap_.armed_base != a_cap_.cur_base) {
      const std::string base = dir + "/xr_capture_prev_" + std::to_string(n);
      const auto* armed = static_cast<const uint8_t*>(capture_mapped_) + a_cap_.armed_base;
      AppswP2WritePpm(base + ".ppm", armed, a_cap_.armed_w, a_cap_.armed_h);
      if (a_cap_.armed_right)  // (the ARMED pair's flag; a mono N-1 has no _right prev)
        AppswP2WritePpm(base + "_right.ppm", armed + size_t(a_cap_.armed_w) * a_cap_.armed_h * 4, a_cap_.armed_w,
                        a_cap_.armed_h);
      a_cap_.prev_color_id = a_cap_.armed_id;
    }
    a_cap_.skipped = 0;
    const uint32_t w = m29_mv_w_, h = m29_mv_h_;
    const auto* bytes = static_cast<const uint8_t*>(a_cap_.mapped);
    const auto write = [&](const std::string& name, VkDeviceSize base, int eye) {
      // MV: 3 channels (RGB of RGBA16F); rows bottom-up (PFM).
      std::string path = dir + "/xr_capture_mv_" + std::to_string(n) + name + ".pfm";
      if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "PF\n%u %u\n-1.0\n", w, h);
        std::vector<float> row(size_t(w) * 3);
        const uint8_t* layer = bytes + base + VkDeviceSize(eye) * w * h * 8;
        for (uint32_t y = h; y-- > 0;) {
          for (uint32_t x = 0; x < w; ++x) {
            uint16_t px[4];
            std::memcpy(px, layer + (size_t(y) * w + x) * 8, 8);
            for (int c = 0; c < 3; ++c) row[size_t(x) * 3 + c] = AppswHalfToFloat(px[c]);
          }
          std::fwrite(row.data(), sizeof(float), row.size(), f);
        }
        std::fclose(f);
      }
      path = dir + "/xr_capture_depth_" + std::to_string(n) + name + ".pfm";
      if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "Pf\n%u %u\n-1.0\n", w, h);
        uint32_t stride = 4;
        AppswDecodeDepth(m29_depth_format_, bytes, &stride);
        const uint8_t* layer = bytes + base + a_cap_.mv_bytes + VkDeviceSize(eye) * w * h * stride;
        std::vector<float> row(w);
        for (uint32_t y = h; y-- > 0;) {
          for (uint32_t x = 0; x < w; ++x)
            row[x] = float(AppswDecodeDepth(m29_depth_format_, layer + (size_t(y) * w + x) * stride, &stride));
          std::fwrite(row.data(), sizeof(float), row.size(), f);
        }
        std::fclose(f);
      }
    };
    for (int eye = 0; eye < 2; ++eye) {
      write(eye ? "_right" : "", 0, eye);
      if (a_cap_.xr) write(std::string(eye ? "_right" : "") + "_xr", a_cap_.mv_bytes + a_cap_.depth_bytes, eye);
    }
    const std::string side = dir + "/xr_capture_p2_" + std::to_string(n) + ".txt";
    if (FILE* f = std::fopen(side.c_str(), "wb")) {
      const AppswP2Config& c = AppswL().cfg;
      const auto mat = [&](const char* key, const float* m) {
        std::fprintf(f, "%s", key);
        for (int i = 0; i < 16; ++i) std::fprintf(f, " %.9g", double(m[i]));
        std::fprintf(f, "\n");
      };
      const auto rec = [&](const char* tag, const AppswRec& r) {
        std::fprintf(f, "%s_id %llu\n%s_t_ns %lld\n%s_ipd %.9g\n%s_depth_flags %u\n%s_depth_src %ux%u %llu\n", tag,
                     (unsigned long long)r.id, tag, (long long)r.t_ns, tag, double(r.ipd), tag, r.depth, tag,
                     r.depth_w, r.depth_h, (unsigned long long)r.depth_src);
        std::fprintf(f, "%s_pose %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", tag, int(r.pose.valid),
                     int(r.pose.position_valid), r.pose.q[0], r.pose.q[1], r.pose.q[2], r.pose.q[3], r.pose.p[0],
                     r.pose.p[1], r.pose.p[2]);
        // E0 follow-up: the camera's left-eye shift (only when set: the sidecar of a frame is HEAD's)
        if (r.pose.eye_shift != 0.0) std::fprintf(f, "%s_eye_shift %.9g\n", tag, r.pose.eye_shift);
        // F2' / F1 (only with their props: the sidecar is HEAD's otherwise): the depth read, the camera's source
        if (g_appsw_822.load(std::memory_order_relaxed))
          std::fprintf(f, "%s_depth822 %d why %u %s\n", tag, (r.depth & quest_census::kDepth822Flag) ? 1 : 0,
                       r.depth822_why, quest_census::Depth822WhyName(r.depth822_why));
        if (g_cam_fifo.load(std::memory_order_relaxed))
          std::fprintf(f, "%s_cam_src %s\n%s_cam_seq %u\n%s_cam_census_seq %u\n%s_cam_ord %llu\n%s_cam_pose %s\n", tag,
                       AppswCamSrcName(r.cam_src), tag, r.cam_seq, tag, r.cam_census_seq, tag,
                       (unsigned long long)r.cam_ord, tag, AppswCamPoseName(r.cam_pose));
        std::string k = std::string(tag) + "_vi";
        mat(k.c_str(), r.vi);
        k = std::string(tag) + "_P";
        mat(k.c_str(), r.P);
      };
      std::fprintf(f,
                   "# P2 capture %u (xr_appsw_presenter.inc): matrices column-major (M[c*4+r]); "
                   "PFM rows bottom-up; MV = cur - prev in the eye-window NDC (x * sx, y GL-up for mvy -1)\n",
                   n);
      std::fprintf(f, "capture %u\nmv_size %u %u\nswapchain %u %u\nring %u %u\ndepth_format %lld\n", n, w, h,
                   swapchain_width_, swapchain_height_, ring_width_, ring_height_, (long long)m29_depth_format_);
      std::fprintf(f, "mvy %d\ndepth_mode %d\nmvscale %d\ndelta_mode %d\nhist %d\nskip %d\nsky_d 0\n", c.mvy, c.depth,
                   c.mvscale, c.delta, c.hist, m29_skip_mode_);
      std::fprintf(f, "reason %s\nwrite %d\nzero_mv %d\nskip_bit %d\ndelta_used %d\n", AppswReasonName(a_cap_.dec.reason),
                   int(a_cap_.dec.write), int(a_cap_.dec.zero_mv), int(a_cap_.dec.skip_bit), int(a_cap_.dec.delta));
      std::fprintf(f, "near_m %.9g\nfar_m %.9g\nnearZ %.9g\nfarZ %.9g\n", double(a_cap_.desc.near_m),
                   double(a_cap_.desc.far_m), double(a_cap_.desc.nearZ), double(a_cap_.desc.farZ));
      std::fprintf(f, "delta_q %.9g %.9g %.9g %.9g\ndelta_t %.9g %.9g %.9g\n", a_cap_.delta.q[0], a_cap_.delta.q[1],
                   a_cap_.delta.q[2], a_cap_.delta.q[3], a_cap_.delta.t[0], a_cap_.delta.t[1], a_cap_.delta.t[2]);
      for (int eye = 0; eye < 2; ++eye) {
        std::fprintf(f, "color_rect_%d %d %d %d %d\nmv_rect_%d %d %d %d %d\nscale_%d %.9g %.9g\n", eye,
                     a_cap_.color[eye].x, a_cap_.color[eye].y, a_cap_.color[eye].w, a_cap_.color[eye].h, eye,
                     a_cap_.mv_rect[eye].x, a_cap_.mv_rect[eye].y, a_cap_.mv_rect[eye].w, a_cap_.mv_rect[eye].h, eye,
                     a_cap_.sx[eye], a_cap_.sy[eye]);
        std::string k = "R_" + std::to_string(eye);
        mat(k.c_str(), a_cap_.ubo.R[eye]);
        k = "Rsky_" + std::to_string(eye);
        mat(k.c_str(), a_cap_.ubo.Rsky[eye]);
        if (eye == 0 && a_cap_.ubo.actor_n[2] > 0.0f) {  // a cutscene's cast (shader = quest_actors::ShaderCast)
          const quest_actors::GpuCast& gc = a_cap_.ubo.cast;
          const int cn = std::min(int(a_cap_.ubo.actor_n[2]), int(quest_actors::kMaxCast));
          std::fprintf(f, "cast_n %d\n", cn);
          for (int e = 0; e < 2; ++e) {
            mat(e ? "cast_toWorld_1" : "cast_toWorld_0", gc.toWorld[e]);
            mat(e ? "cast_toPrev_1" : "cast_toPrev_0", gc.toPrev[e]);
          }
          for (int i = 0; i < cn; ++i) {
            const quest_actors::GpuCastActor& ca = gc.actors[i];
            const int first = int(ca.range[0]), count = int(ca.range[1]);
            std::fprintf(f, "cast_%d sphere %.9g %.9g %.9g %.9g first %d count %d\n", i, ca.sphere[0], ca.sphere[1],
                         ca.sphere[2], ca.sphere[3], first, count);
            for (int j = first; j < first + count && j < int(quest_actors::kMaxCastParts); ++j) {
              const quest_actors::GpuCastPart& t = gc.parts[j];
              std::fprintf(f, "part_%d", j);
              for (const float* row : {t.a, t.b, t.d[0], t.d[1], t.d[2]})
                std::fprintf(f, " %.9g %.9g %.9g %.9g", row[0], row[1], row[2], row[3]);
              std::fprintf(f, "\n");
            }
          }
        }
        // The actor blocks of this eye (0 = camera vectors only; shader = quest_actors::ShaderDelta)
        const int an = int(a_cap_.ubo.actor_n[eye]);
        std::fprintf(f, "actor_n_%d %d\n", eye, an);
        for (int i = 0; i < an && i < quest_actors::kMaxGpu; ++i) {
          const quest_actors::GpuActor& b = a_cap_.ubo.actors[eye][i];
          std::fprintf(f, "actor_%d_%d rect %.9g %.9g %.9g %.9g lo %.9g %.9g %.9g %.9g hi %.9g %.9g %.9g %.9g\n", eye, i,
                       b.rect[0], b.rect[1], b.rect[2], b.rect[3], b.lo[0], b.lo[1], b.lo[2], b.lo[3], b.hi[0], b.hi[1],
                       b.hi[2], b.hi[3]);
          k = "actor_" + std::to_string(eye) + "_" + std::to_string(i) + "_toLocal";
          mat(k.c_str(), b.toLocal);
          k = "actor_" + std::to_string(eye) + "_" + std::to_string(i) + "_toPrev";
          mat(k.c_str(), b.toPrev);
        }
      }
      if (const int fifo_mode = g_cam_fifo.load(std::memory_order_relaxed))  // The record = the FIFO entry
        std::fprintf(f, "cam_fifo_mode %d\n", fifo_mode);
      if (g_appsw_822.load(std::memory_order_relaxed))  // Cur / prev_depth822 say which depth each read
        std::fprintf(f, "depth822_mode 1\n");
      rec("cur", a_cap_.cur);
      std::fprintf(f, "have_prev %d\nprev_ipd_filled %d\nlast_shown_before %llu\nmax_gap %llu\nhist_rule %d\n",
                   int(a_cap_.have_prev), int(a_cap_.prev_ipd_filled), (unsigned long long)a_cap_.last_shown_before,
                   (unsigned long long)kAppswMaxGap, c.hist);
      if (a_cap_.have_prev) rec("prev", a_cap_.prev);
      // P2 diagnostics D1 (xr_census.inc; debug.gta4.xr_appsw_census 1 only): the pair's bindings + candidate cameras.
      CensusSidecar(f, "cur", a_cap_.cur.id);
      if (a_cap_.have_prev) CensusSidecar(f, "prev", a_cap_.prev.id);
      if (g_appsw_d2.load(std::memory_order_relaxed))  // D2: the dual depth of this capture (written when read back);
        // depth1 / depth2 PFMs hold the STORED depth (oracle depth mode 2; depth_mode above is the delivered
        // xr_capture_depth_N's)
        std::fprintf(f, "depth2_json xr_capture_%u_depth2.json\ndepth2_mode 2\ndepth1_mode 2\n", n);
      std::fprintf(f, "xr_copy %d\nprev_color_id %llu\nprev_color %d\nprev_right %d\ncur_right %d\nskip_mode %d\n",
                   int(a_cap_.xr), (unsigned long long)a_cap_.prev_color_id, a_cap_.prev_color_id ? 1 : 0,
                   int(a_cap_.prev_color_id && a_cap_.armed_right), int(a_cap_.cur_right), m29_skip_mode_);
      std::fclose(f);
    }
    AppswP2CaptureArm(a_cap_.cur_right);  // this pair's colour may be the next one's N-1
    AppswDepth2Queue(n, a_cap_.cur.id);    // P2 diagnostics D2 (debug.gta4.xr_appsw_depth2 1 only)
    QLOG(ANDROID_LOG_WARN, "appsw p2 capture %u written: xr_capture_mv_%u[_right].pfm, xr_capture_depth_%u[_right].pfm, "
         "xr_capture_p2_%u.txt (ids %llu <- %llu, reason %s, prev colour %s)", n, n, n, n,
         (unsigned long long)a_cap_.cur.id, (unsigned long long)(a_cap_.have_prev ? a_cap_.prev.id : 0),
         AppswReasonName(a_cap_.dec.reason), a_cap_.prev_color_id ? "xr_capture_prev_N[_right].ppm" : "none");
  }

  // ---- report (M29Tail; every ~5 s) ----
  // logcat cut the "XR present" line at ~1 KB (__android_log_print's 1024-byte buffer), so the P2 data are no longer a
  // tail of it: two lines of their own, each well under 1 KB ("appsw p2: ..." decisions / bits / poll / GPU, "appsw p2
  // census: ..." the frame census), logged right before "XR present"; the "XR present" line is unchanged up to the P0
  // tail. Returns "" (the M29Tail call site stays).
  std::string AppswP2Tail(double seconds) {
    if (!AppswL().on) return std::string();
    const auto per = [seconds](uint32_t n) { return seconds > 0.0 ? double(n) / seconds : 0.0; };
    AppswShared& a = AppswS();
    AppswRetiredSweep(false);  // retired small targets also go with the recorder off
    AppswP2CaptureIdle();
    AppswDepth2Tail();  // P2 diagnostics D2: its census line (debug.gta4.xr_appsw_depth2 1 only)
    uint32_t presents, scenes, multi, tagged, both, mono, left, none, untagged, cdepth, cnodepth, made, tfail, sw, sh,
        changes, cdropped, freed;
    AppswViewCensus views;
    uint32_t q_over, q_coll, q_empty;
    int q_n, camera_tid, present_tid;
    M29Window rec_gpu;
    {
      std::lock_guard<std::mutex> lock(a.m);
      presents = a.presents, scenes = a.scenes, multi = a.multi_view, tagged = a.tagged, both = a.depth_both,
      mono = a.depth_mono, left = a.depth_left, none = a.depth_none, untagged = a.depth_untagged,
      cdepth = a.copies_depth, cnodepth = a.copies_nodepth, made = a.targets_made, tfail = a.target_fail;
      sw = a.src_w, sh = a.src_h, changes = a.src_changes;
      cdropped = a.copies_dropped, freed = a.targets_freed_xr;
      views = a.views;
      a.views.views0 = a.views.views1 = a.views.views2 = a.views.two_then_zero = 0;  // (keeps `last`)
      q_over = a.camq.overflow, q_coll = a.camq.collapses, q_empty = a.camq.empty, q_n = a.camq.n;
      a.camq.overflow = a.camq.collapses = a.camq.empty = 0;
      camera_tid = a.camera_tid, present_tid = a.present_tid;
      a.rec_gpu_us.MoveTo(rec_gpu);
      a.presents = a.scenes = a.multi_view = a.tagged = a.depth_both = a.depth_mono = a.depth_left = a.depth_none =
          a.depth_untagged = a.copies_depth = a.copies_nodepth = a.src_changes = a.copies_dropped =
              a.targets_freed_xr = 0;
    }
    if (!a_tid_logged_ && camera_tid && present_tid) {
      a_tid_logged_ = true;
      QLOG(ANDROID_LOG_WARN, "appsw p2 tid: FrameCamera / FrameProjection tid %d, FramePresented tid %d (%s)",
           camera_tid, present_tid, camera_tid == present_tid ? "one thread" : "two threads");
    }
    uint32_t skips = 0;
    for (uint32_t k : a_skip_) skips += k;
    char text[1000];
    std::snprintf(
        text, sizeof(text),
        "appsw p2: %s written %.1f/s (fail %u) skip %.1f/s [ok %u repeat %u wait %u menu %u all %u cut %u nohist %u "
        "nodepth %u noscene %u nocam %u gap %u] bits [repeat %u wait %u menu %u all %u cut %u nohist %u nodepth %u "
        "noscene %u nocam %u gap %u] detached %u (detaches %u) nohook %u skip_mode %d; poll ok %u fail %u us p50 %.0f "
        "p95 %.0f; "
        "xr_gpu_us p50 %.0f p95 %.0f max %.0f n %u lost %u; rec_gpu_us p50 %.0f p95 %.0f max %.0f n %u",
        appsw_p2_ ? "on" : (a_trip_.tripped ? "TRIPPED" : "OFF"), per(a_writes_), a_write_fail_, per(skips),
        a_reason_[kAppswOk], a_reason_[kAppswRepeat], a_reason_[kAppswWait], a_reason_[kAppswMenu],
        a_reason_[kAppswAll], a_reason_[kAppswCutR], a_reason_[kAppswNohist], a_reason_[kAppswNodepth],
        a_reason_[kAppswNoscene], a_reason_[kAppswNocam], a_reason_[kAppswGap], a_skip_[kAppswRepeat],
        a_skip_[kAppswWait], a_skip_[kAppswMenu], a_skip_[kAppswAll], a_skip_[kAppswCutR], a_skip_[kAppswNohist],
        a_skip_[kAppswNodepth], a_skip_[kAppswNoscene], a_skip_[kAppswNocam], a_skip_[kAppswGap], a_detached_, a_attach_.detaches, a_nohook_, m29_skip_mode_,
        a_poll_ok_, a_poll_fail_, M29Percentile(a_poll_us_, 50), M29Percentile(a_poll_us_, 95),
        M29Percentile(a_gpu_us_, 50), M29Percentile(a_gpu_us_, 95), a_gpu_us_.max, a_gpu_us_.n, a_gpu_lost_,
        M29Percentile(rec_gpu, 50), M29Percentile(rec_gpu, 95), rec_gpu.max, rec_gpu.n);
    QLOG(ANDROID_LOG_WARN, "%s", text);
    std::snprintf(
        text, sizeof(text),
        "appsw p2 census: presents %u scenes %u multi_view %u; views per present 0: %u 1: %u 2+: %u two_then_zero %u; "
        "camq %s backlog %d overflow %u collapses %u empty %u; depth tagged %u both %u mono %u left %u none %u "
        "untagged %u; copies depth %u nodepth %u dropped %u; src %ux%u changes %u targets %u fail %u freed %u; prerec "
        "rec %u hits %u; reproj_fail %u delta_fail %u prev_ipd_fill %u caps %u cap_skips %u cap_us p50 %.0f max %.0f n %u",
        presents, scenes, multi, views.views0, views.views1, views.views2, views.two_then_zero,
        AppswL().cfg.camq ? "fifo" : "off", q_n, q_over, q_coll, q_empty, tagged, both, mono, left, none, untagged,
        cdepth, cnodepth, cdropped, sw, sh, changes, made, tfail, freed, a_prerec_records_, a_prerec_hits_,
        a_reproj_fail_, a_delta_fail_, a_prev_ipd_fill_, a_caps_, a_cap_skips_, M29Percentile(a_cap_us_, 50),
        a_cap_us_.max, a_cap_us_.n);
    QLOG(ANDROID_LOG_WARN, "%s", text);
    if (a_win_mode_ != kAppswWinOff) [[unlikely]] {  // APPSW_WIN: the 5 s engagement / guard line
      AppswWinArea rec_area;
      uint32_t rec_untagged = 0;
      {
        std::lock_guard<std::mutex> lock(a.m);
        rec_area = a.win_rec_area;
        rec_untagged = a.win_rec_untagged;
        a.win_rec_area.Reset();
        a.win_rec_untagged = 0;
      }
      char wline[600];
      AppswWinFormat(wline, sizeof(wline), a_win_mode_, a_win_guard_, rec_area, rec_untagged, a_win_mv_area_,
                     a_win_area_changes_);
      QLOG(ANDROID_LOG_WARN, "appsw win: %s", wline);
      a_win_guard_.ResetWindow();
      a_win_mv_area_.Reset();
      a_win_area_changes_ = 0;
    }
    char a1[200], a2[200], a3[200], a4[200];
    M29FormatPct(a1, sizeof(a1), "dp_m", a_dp_m_);
    M29FormatPct(a2, sizeof(a2), "da_deg", a_da_deg_);
    M29FormatPct(a3, sizeof(a3), "jerk_m", a_jerk_t_);
    M29FormatPct(a4, sizeof(a4), "jerk_deg", a_jerk_r_);
    QLOG(ANDROID_LOG_WARN,
         "appsw p2 delta (appSpaceDeltaPose per pair, LOCAL) %s; %s; %s; %s; cuts jerk_t %u jerk_r %u disc %u fov %u "
         "(thresholds max(%.3f m, %.2f |D|) max(%.2f deg, %.2f |rho|) fov %.3f)",
         a1, a2, a3, a4, a_cut_why_[0], a_cut_why_[1], a_cut_why_[2], a_cut_why_[3], AppswL().cfg.cut.m,
         AppswL().cfg.cut.rel, AppswL().cfg.cut.deg, AppswL().cfg.cut.rel, AppswL().cfg.cut.fov);
    AppswActorsReport();
    {
      quest_swb::PassUs passes;  // SWB: our AppSW passes' GPU timestamps of this window
      passes.mv_p50 = M29Percentile(a_gpu_us_, 50);
      passes.mv_p95 = M29Percentile(a_gpu_us_, 95);
      passes.mv_n = a_gpu_us_.n;
      passes.depth_p50 = M29Percentile(rec_gpu, 50);
      passes.depth_p95 = M29Percentile(rec_gpu, 95);
      passes.depth_n = rec_gpu.n;
      Sw2Report(seconds, passes);
    }
    for (uint32_t& k : a_reason_) k = 0;
    for (uint32_t& k : a_skip_) k = 0;
    for (uint32_t& k : a_cut_why_) k = 0;
    a_writes_ = a_write_fail_ = a_detached_ = a_nohook_ = a_gpu_lost_ = a_prerec_records_ = a_prerec_hits_ = 0;
    a_reproj_fail_ = a_delta_fail_ = a_prev_ipd_fill_ = a_poll_ok_ = a_poll_fail_ = a_cap_skips_ = 0;
    a_gpu_us_.Reset();
    a_poll_us_.Reset();
    a_cap_us_.Reset();
    a_dp_m_.Reset();
    a_da_deg_.Reset();
    a_jerk_t_.Reset();
    a_jerk_r_.Reset();
    return std::string();
  }

  // ---- teardown (M29DestroyAppsw: after DeviceWaitIdle in Destroy, or a P0 refusal mid-session) ----
  void AppswP2Destroy() {
    if (!a_built_) return;
    State& s = S();
    Device& d = s.vk;
    // The latch's records first (their passes read the UBO / set). A record left unproven (a D1 wait error) may
    // still run a pass: P2 stops, its objects stay until the teardown (after DeviceWaitIdle every record is
    // released, so this drain is true there).
    if (!Xr2Drain(quest_xr2::kDrainP2)) {
      QLOG(ANDROID_LOG_ERROR, "appsw p2: destroy deferred to the teardown (an XR-2 record is unproven after a D1 wait error)");
      appsw_p2_ = false;
      g_appsw_p2.store(false, std::memory_order_relaxed);
      g_appsw_rec.store(false, std::memory_order_relaxed);
      return;
    }
    appsw_p2_ = false;
    g_appsw_p2.store(false, std::memory_order_relaxed);
    g_appsw_rec.store(false, std::memory_order_relaxed);
    if (fence_) d.WaitForFences(s.device, 1, &fence_, VK_TRUE, 1000000000);  // the last MV pass / capture
    AppswFn& f = afn_;
    if (a_pool_) {
      AppswP2DropPrerec();
      d.DestroyCommandPool(s.device, a_pool_, nullptr);
    }
    if (a_cap_pool_) d.DestroyCommandPool(s.device, a_cap_pool_, nullptr);
    AppswP2CaptureFree();
    if (a_ubo_buf_) d.DestroyBuffer(s.device, a_ubo_buf_, nullptr);
    if (a_ubo_mem_) d.FreeMemory(s.device, a_ubo_mem_, nullptr);
    if (a_dpool_ && f.DestroyDescriptorPool) f.DestroyDescriptorPool(s.device, a_dpool_, nullptr);
    if (a_pipe_ && f.DestroyPipeline) f.DestroyPipeline(s.device, a_pipe_, nullptr);
    if (a_win_pipe_ && f.DestroyPipeline) f.DestroyPipeline(s.device, a_win_pipe_, nullptr);  // APPSW_WIN
    if (a_layout_ && f.DestroyPipelineLayout) f.DestroyPipelineLayout(s.device, a_layout_, nullptr);
    if (a_set_layout_ && f.DestroyDescriptorSetLayout) f.DestroyDescriptorSetLayout(s.device, a_set_layout_, nullptr);
    if (a_vs_ && f.DestroyShaderModule) f.DestroyShaderModule(s.device, a_vs_, nullptr);
    if (a_fs_ && f.DestroyShaderModule) f.DestroyShaderModule(s.device, a_fs_, nullptr);
    if (a_qp_ && f.DestroyQueryPool) f.DestroyQueryPool(s.device, a_qp_, nullptr);
    a_pool_ = a_cap_pool_ = VK_NULL_HANDLE;
    a_cap_cb_ = VK_NULL_HANDLE;
    a_cap_ = AppswCapture{};
    a_ubo_buf_ = VK_NULL_HANDLE;
    a_ubo_mem_ = VK_NULL_HANDLE;
    a_ubo_map_ = nullptr;
    a_dpool_ = VK_NULL_HANDLE;
    for (VkDescriptorSet& set : a_sets_) set = VK_NULL_HANDLE;
    for (VkImageView& v : a_set_view_) v = VK_NULL_HANDLE;
    a_pipe_ = VK_NULL_HANDLE;
    a_win_pipe_ = VK_NULL_HANDLE;
    a_layout_ = VK_NULL_HANDLE;
    a_set_layout_ = VK_NULL_HANDLE;
    a_vs_ = a_fs_ = VK_NULL_HANDLE;
    a_qp_ = VK_NULL_HANDLE;
    a_gpu_pending_ = a_write_pending_ = a_have_dec_ = false;
    a_slot_res_ = false;
    a_next_qbase_ = a_gpu_qbase_ = 0;
    a_built_ = false;
  }
