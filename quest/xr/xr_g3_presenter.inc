// The XR thread's part, included inside class Presenter (quest_xr.cpp, private section). Only reached with
// g3_mode_ 2 / 3 (G3AfterEndFrame, G3Retire), G3XrLive() (G3FrameImages: mode 2, or mode 3 once its calibration
// passed) or g3_mode_ >= 1 (G3AfterSwapchain, G3DestroySwapchainViews, G3Report).

  // ---- members ----
  int g3_mode_ = 0;                                // G().mode at Create (debug.gta4.xr_g3)
  // Mode 3 "srgb" (18): the XR thread runs today's mode-0 frame (CopyToSwapchain: acquire, wait, copy, release) until
  // the calibration passed; then g3_live_ (XR thread only) switches the frame to the G3 decision for the session. A
  // failed calibration leaves it false for good (today's path, "g3 mode 3 (srgb) not chosen").
  bool g3_live_ = false;
  bool g3_srgb_logged_ = false;
  bool G3XrLive() const { return g3_mode_ == 2 || g3_live_; }
  XrSwapchain layer_swapchain_ = XR_NULL_HANDLE;  // modes 2 / 3 live: the swapchain of the last release (B2, 3.D)
  int last_copy_sc_ = -1;                          // XR-2 copy in flight with fence_: swapchain, image (kHeld rule)
  int64_t last_copy_index_ = -1;
  bool g3_setup_done_ = false;
  XrG3Counters g3c_;  // XR thread counters of the 5 s window
  XrG3Stuck g3_stuck_;
  XrG3Order g3_order_;
  // Pose oracle (10.3): the pose the projection layer must carry after a release, recomputed from the independent
  // source (a fresh tag lookup of the released guest image) under the rule; checked once per release.
  HeadPose g3_expected_pose_;
  bool g3_expect_ = false;
  bool g3_neg4_pending_ = false, g3_neg4_valid_ = false, g3_neg4_src_bad_ = false;
  uint32_t g3_neg4_n_ = 0;
  int64_t g3_next_poll_ms_ = 0;
  // the ready ring serials newer than shown_serial_ seen by G3PeekNewestReady (ring_skipped is counted from them at a
  // release, without another ring_mutex round).
  uint64_t g3_ready_serials_[kSlots] = {};
  int g3_ready_count_ = 0;

  static int64_t G3NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  XrSwapchain G3Swapchain(int sc) const { return sc == 0 ? swapchain_ : G().sw[sc].swapchain; }
  VkImage G3Image(int sc, uint32_t index) const {
    return sc == 0 ? swapchain_images_[index] : G().sw[sc].images[index];
  }

  // CreateSwapchain, mode >= 1, after swapchain_ was made MUTABLE with the format list: the views (R8G8B8A8_UNORM,
  // one per image and layer) and, mode 2 with B2, the second swapchain. `info` is the create info of the first one.
  // Mode 3: swapchain_ is today's (no MUTABLE, no list; `info` byte for byte mode 0's): SRGB views of the SRGB images
  // (legal without MUTABLE: the image's own format), B2's second swapchain from the same `info`.
  void G3AfterSwapchain(const XrSwapchainCreateInfo& info, uint32_t width, uint32_t height) {
    Xr& x = X();
    G3& g = G();
    const bool srgb = g3_mode_ == kXrG3ModeSrgb;
    g.width = width;
    g.height = height;
    g.sw[0].swapchain = swapchain_;
    g.sw[0].images = swapchain_images_;
    ++g.sw_generation;
    if (XrG3Writes(g3_mode_) && g.targets == 2) {
      XrSwapchain second = XR_NULL_HANDLE;
      const XrResult r = x.CreateSwapchain(session_, &info, &second);
      if (XR_FAILED(r)) {
        QLOG(ANDROID_LOG_ERROR, "g3: second swapchain failed (%d); targets 1 (B1)", r);
        g.targets = 1;
      } else {
        uint32_t count = 0;
        x.EnumerateSwapchainImages(second, 0, &count, nullptr);
        std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        x.EnumerateSwapchainImages(second, count, &count,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        g.sw[1].swapchain = second;
        g.sw[1].images.clear();
        for (const auto& image : images) g.sw[1].images.push_back(image.image);
      }
    }
    if (!XrG3Writes(g3_mode_)) g.targets = 1;
    const VkFormat view_format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    bool views_ok = G3LoadFunctions();
    for (int sc = 0; views_ok && sc < g.targets; ++sc) {
      G3Sw& sw = g.sw[sc];
      sw.views.assign(sw.images.size() * 2, VK_NULL_HANDLE);
      for (size_t i = 0; views_ok && i < sw.images.size(); ++i) {
        for (uint32_t layer = 0; layer < 2; ++layer) {
          sw.views[i * 2 + layer] = G3CreateView(sw.images[i], view_format, layer);
          views_ok = views_ok && sw.views[i * 2 + layer] != VK_NULL_HANDLE;
        }
      }
    }
    if (srgb) {
      QLOG(ANDROID_LOG_WARN,
           "g3 swapchain %ux%u SRGB (srgb views, no mutable) images %zu x %d swapchain(s)%s; g3 targets %d", width,
           height, swapchain_images_.size(), g.targets, views_ok ? "" : " (VIEWS FAILED)", g.targets);
    } else {
      QLOG(ANDROID_LOG_WARN, "g3 swapchain %ux%u SRGB+mutable list=%d images %zu x %d swapchain(s)%s; g3 targets %d",
           width, height, int(g.format_list), swapchain_images_.size(), g.targets, views_ok ? "" : " (VIEWS FAILED)",
           g3_mode_ == 2 ? g.targets : 0);
    }
    if (!views_ok && XrG3Writes(g3_mode_)) G3Fail("swapchain views");
  }

  void G3DestroySwapchainViews() {
    G3& g = G();
    if (!g.fn_loaded || !g.fn_ok) return;
    for (G3Sw& sw : g.sw) {
      for (VkImageView view : sw.views) {
        if (view) g.fn.DestroyImageView(S().device, view, nullptr);
      }
      sw.views.clear();
    }
  }

  // Mode 3 not chosen: B2's second swapchain and its SRGB views go at once, targets 1, so the fallback session
  // holds today's resources (one swapchain). Safe here: before `calibrated` nothing of swapchain 1 was ever
  // acquired, written or put in a descriptor set (the presenter claims nothing: miss calib / failed); the XR thread
  // ran only swapchain_ (CopyToSwapchain). PrerecordedCopy's key count follows g.targets (one rebuild).
  void G3SrgbDropSecond() {
    G3& g = G();
    G3Sw& sw = g.sw[1];
    const bool had = sw.swapchain != XR_NULL_HANDLE;
    if (g.fn_loaded && g.fn_ok) {
      for (VkImageView view : sw.views) {
        if (view) g.fn.DestroyImageView(S().device, view, nullptr);
      }
    }
    if (had) X().DestroySwapchain(sw.swapchain);
    sw = G3Sw{};
    if (had || g.targets != 1) {
      QLOG(ANDROID_LOG_WARN, "g3 mode 3 (srgb): second swapchain %s; targets %d -> 1", had ? "destroyed" : "none",
           g.targets);
    }
    g.targets = 1;
  }

  // Mode 3, XR thread, after the calibration step: true once live (this frame arms). Before: the frame stays on
  // today's mode-0 path (nothing armed, nothing waited; an image whose wait timed out stays acquired_index_). When the
  // calibration passed: that acquired image (if any) becomes target 0's kAcquired (its wait is retried below, as the
  // mode-0 path would), the layer swapchain is swapchain_ (the last mode-0 release), g3_live_ for the session.
  bool G3SrgbGoLive() {
    G3& g = G();
    if (g.failed.load(std::memory_order_acquire)) {
      if (!g3_srgb_logged_) {
        g3_srgb_logged_ = true;
        QLOG(ANDROID_LOG_ERROR, "g3 mode 3 (srgb) not chosen: %s; today's copy path for the session",
             g.failed_why.load(std::memory_order_acquire));
        G3SrgbDropSecond();
      }
      return false;
    }
    if (!g.calibrated.load(std::memory_order_acquire)) return false;
    if (acquired_index_ >= 0) {
      XrG3Target& t = g.target[0];
      t.index = uint32_t(acquired_index_);
      t.state.store(kXrG3Acquired, std::memory_order_release);
      acquired_index_ = -1;
    }
    layer_swapchain_ = swapchain_;
    g3_live_ = true;
    const uint32_t conv =
        XrG3ChooseConv(REXCVAR_GET(gta4_quest_xr_g3_conv), g.hw_ok.load(), g.lut_ok.load()).conv;
    QLOG(ANDROID_LOG_WARN, "g3 mode 3 (srgb) live: conv %s (hw %s lut %s), targets %d", XrG3ConvName(conv),
         g.hw_ok.load() ? "ok" : "NO", g.lut_ok.load() ? "ok" : "NO", g.targets);
    return true;
  }

  // ---- modes 2 / 3, after xrEndFrame: one-time setup + calibration, the hold poll, the oracle thread, arming ----
  void G3AfterEndFrame(int64_t period_ns, std::chrono::steady_clock::time_point end_time) {
    if (swapchain_ == XR_NULL_HANDLE || failed_) return;
    State& s = S();
    G3& g = G();
    Xr& x = X();
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (!g3_setup_done_) {
      g3_setup_done_ = true;
      G3Setup();
    }
    G3CalibStep();  // one non-blocking step per XR frame until the calibration is done
    if (g3_mode_ == kXrG3ModeSrgb && !g3_live_ && !G3SrgbGoLive()) return;  // mode 3: today's path until calibrated
    const int64_t now_ms = G3NowMs();
    if (now_ms >= g3_next_poll_ms_) {
      g3_next_poll_ms_ = now_ms + 1000;
      // 8: xr_capture / xr_check / xr2_skip route the next publications to the ring (the copy path).
      const bool hold = CaptureRequested() || (check_swapchain_ && CheckRequested()) || Xr2Skip();
      g.hold.store(hold, std::memory_order_release);
      G3Oracle& o = g.oracle;
      if (REXCVAR_GET(gta4_quest_xr_g3_oracle) > 0 && !o.running.load(std::memory_order_acquire) &&
          g.ready.load(std::memory_order_acquire)) {
        // The readback before the release needs TRANSFER_SRC on the swapchain(s): debug.gta4.xr_check 1 at launch.
        if (!check_swapchain_) {
          static bool logged = false;
          if (!logged) QLOG(ANDROID_LOG_ERROR, "g3 oracle: needs setprop debug.gta4.xr_check 1 at launch; no samples");
          logged = true;
        } else {
          o.stop = false;
          o.thread = std::thread(G3OracleMain);
          o.running.store(true, std::memory_order_release);
          QLOG(ANDROID_LOG_WARN, "g3 oracle thread started");
        }
      }
    }
    const bool readback_pending = G3ReadbackPending();
    for (int i = 0; i < g.targets; ++i) {
      XrG3Target& t = g.target[i];
      uint32_t state = t.state.load(std::memory_order_acquire);
      const XrSwapchain sc = G3Swapchain(i);
      if (state == kXrG3None) {
        uint32_t index = 0;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        const XrResult acquired = x.AcquireSwapchainImage(sc, &acquire, &index);
        if (XR_FAILED(acquired)) {
          ++acquire_failures_;
          last_failure_ = acquired;
          continue;
        }
        t.index = index;
        t.state.store(kXrG3Acquired, std::memory_order_release);
        state = kXrG3Acquired;
      }
      if (state == kXrG3Acquired) {
        const int64_t spent = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - end_time).count();
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XrG3ArmTimeoutNs(period_ns, spent);
        const XrResult waited = x.WaitSwapchainImage(sc, &wait);
        if (waited == XR_SUCCESS) {
          const uint32_t next = XrG3ArmedState(copy_pending_, last_copy_sc_, last_copy_index_, readback_pending,
                                               g.oracle.rb_sc, g.oracle.rb_index, i, t.index);
          t.arm_seq.store(++g.arm_seq, std::memory_order_relaxed);
          ++g3c_.armed;
          if (next == kXrG3Held) ++g3c_.held;
          t.state.store(next, std::memory_order_release);
        } else if (waited == XR_TIMEOUT_EXPIRED) {
          ++g3c_.arm_timeout;  // stays kAcquired: the same index is waited next frame (2.1)
        } else {
          ++wait_failures_;
          last_failure_ = waited;
        }
      }
    }
    (void)s;
    g3c_.arm_ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  }

  void G3Setup() {
    G3& g = G();
    if (g.failed.load()) return;
    if (!G3LoadFunctions()) {
      G3Fail("device functions");
      return;
    }
    if (!G3CreatePipelines(g.width, g.height)) {
      G3Fail("pipeline / timeline");
      return;
    }
    g.ready.store(true, std::memory_order_release);
    G3CalibStart();
  }

  // ---- calibration (5.3, 10.4), XR thread, before the first G3 write (publications: miss_calib) ----
  // never blocks the XR loop. G3CalibStart creates the objects and starts the pattern on a worker; G3CalibStep (once
  // per XR frame after xrEndFrame) records / submits on xr_queue when the worker is done, polls the fence (no wait),
  // hands the CPU loops to the worker, and finishes. A pass not done in 2 s: g3_failed, the objects stay until
  // G3DestroyDeviceObjects (after DeviceWaitIdle): never destroyed while the GPU may use them.
  using G3Clock = std::chrono::steady_clock;

  void G3CalibFail(const char* why, bool gpu_may_run) {
    G3CalibJob& c = G().calib;
    G3CalibJoinWorker();
    if (!gpu_may_run) G3CalibDestroyObjects();
    c.stage = kG3CalibFailed;
    G3Fail(why);
  }

  template <typename Fn>
  void G3CalibRunWorker(int stage, Fn fn) {
    G3CalibJob& c = G().calib;
    G3CalibJoinWorker();
    c.worker_done.store(false, std::memory_order_relaxed);
    c.stage = stage;
    c.worker = std::thread([fn, &c]() {
      fn();
      c.worker_done.store(true, std::memory_order_release);
    });
  }

  void G3CalibStart() {
    State& s = S();
    Device& d = s.vk;
    G3& g = G();
    G3CalibJob& c = g.calib;
    const uint32_t w = g.width, h = g.height;
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      if (s.width != w || s.height != h) {
        c.stage = kG3CalibFailed;
        G3Fail("calib: ring extent != swapchain extent");
        return;
      }
    }
    c.t0 = G3Clock::now();
    c.w = w;
    c.h = h;
    const VkDeviceSize image_size = VkDeviceSize(w) * h * 4;
    // Objects: the RGBA16F source (2 layers, as the stereo twin), the blit targets (ring format / extent), the test
    // image made like a swapchain image (SRGB, MUTABLE, {SRGB, UNORM}), the LUT (RGBA8_UINT 256 x 256: texel = half
    // pattern, component = channel), readback / staging buffers.
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    info.extent = {w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = 2;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool ok = G3CreateImage(info, &c.src, &c.src_memory);
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.arrayLayers = 1;
    info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    for (int l = 0; ok && l < 2; ++l) ok = G3CreateImage(info, &c.blit[l], &c.blit_memory[l]);
    // Mode 3 (18): the test image is made like today's swapchain image (SRGB, no MUTABLE, no list; + TRANSFER_SRC for
    // the readback), viewed SRGB; the table image is R32G32B32A32_SFLOAT 256 x 257 (rows 0..32 hold the probe table
    // during the first pass, then the composite + the byte row); the probe result needs no extra image.
    const bool srgb = g3_mode_ == kXrG3ModeSrgb;
    const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
    VkImageFormatListCreateInfo list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    list.viewFormatCount = 2;
    list.pViewFormats = formats;
    VkImageCreateInfo test_info = info;
    test_info.pNext = srgb ? nullptr : &list;
    test_info.flags = srgb ? 0 : VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    test_info.format = VK_FORMAT_R8G8B8A8_SRGB;
    test_info.arrayLayers = 2;
    test_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (srgb) test_info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;  // the swapchain's usage (+ TRANSFER_SRC)
    if (ok) ok = G3CreateImage(test_info, &c.test, &c.test_memory);
    const VkFormat lut_format = srgb ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R8G8B8A8_UINT;
    if (ok && !g.lut_image) {
      VkImageCreateInfo lut_info = info;
      lut_info.format = lut_format;
      lut_info.extent = {256, srgb ? kXrG3SrgbTableRows : 256u, 1};
      lut_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
      ok = G3CreateImage(lut_info, &g.lut_image, &g.lut_memory);
      if (ok) {
        g.lut_view = G3CreateView(g.lut_image, lut_format, 0);
        ok = g.lut_view != VK_NULL_HANDLE;
      }
    }
    for (uint32_t l = 0; ok && l < 2; ++l) {
      c.src_view[l] = G3CreateView(c.src, VK_FORMAT_R16G16B16A16_SFLOAT, l);
      c.test_view[l] = G3CreateView(c.test, srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, l);
      ok = c.src_view[l] && c.test_view[l];
    }
    const VkDeviceSize lut_bytes = srgb ? VkDeviceSize(256) * kXrG3SrgbTableRows * 16 : VkDeviceSize(256) * 256 * 4;
    ok = ok && G3CreateBuffer(c.staging, VkDeviceSize(w) * h * 2 * 8) &&
         G3CreateBuffer(c.readback_blit, image_size * 2) && G3CreateBuffer(c.readback_test, image_size * 2) &&
         G3CreateBuffer(c.lut_staging, lut_bytes);
    if (ok) {
      c.descriptors = G3CreateDescriptorPool(2);
      ok = c.descriptors != VK_NULL_HANDLE;
      for (int l = 0; ok && l < 2; ++l) {
        c.sets[l] = G3AllocateSet(c.descriptors, c.src_view[l]);
        ok = c.sets[l] != VK_NULL_HANDLE;
      }
    }
    if (ok) {
      VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
      pool_info.queueFamilyIndex = s.family;
      ok = d.CreateCommandPool(s.device, &pool_info, nullptr, &c.pool) == VK_SUCCESS;
      VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      allocate.commandPool = c.pool;
      allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      allocate.commandBufferCount = 2;
      ok = ok && d.AllocateCommandBuffers(s.device, &allocate, c.commands) == VK_SUCCESS;
      VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
      ok = ok && d.CreateFence(s.device, &fence_info, nullptr, &c.fence) == VK_SUCCESS;
    }
    if (!ok) {
      G3CalibFail("calib: objects", false);
      return;
    }
    c.calib = std::make_unique<XrG3Calib>();
    if (srgb) c.probe = std::make_unique<XrG3SrgbProbe>();
    // Worker: the pattern (XrG3CalibPattern), layer-major, RGBA16F (mode 3: and the probe table, rows 0..32).
    G3CalibJob* job = &c;
    G3CalibRunWorker(kG3CalibPattern, [job, srgb]() {
      auto* halves = static_cast<uint16_t*>(job->staging.mapped);
      for (uint32_t l = 0; l < 2; ++l)
        for (uint32_t y = 0; y < job->h; ++y)
          for (uint32_t x = 0; x < job->w; ++x)
            for (uint32_t ch = 0; ch < 4; ++ch)
              halves[((size_t(l) * job->h + y) * job->w + x) * 4 + ch] = XrG3CalibPattern(x, y, l, ch, job->w);
      if (srgb) XrG3SrgbProbeTable(static_cast<float*>(job->lut_staging.mapped));
    });
  }

  // Mode 3: the table image <- lut_staging rows 0..rows-1 (UNDEFINED -> TRANSFER_DST -> SHADER_READ_ONLY).
  void G3CalibUploadTable(VkCommandBuffer command, uint32_t rows) {
    Device& d = S().vk;
    G3& g = G();
    VkImageMemoryBarrier upload = ImageBarrier(g.lut_image, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                               VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &upload);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {256, rows, 1};
    d.CmdCopyBufferToImage(command, g.calib.lut_staging.buffer, g.lut_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &region);
    VkImageMemoryBarrier ready = ImageBarrier(g.lut_image, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &ready);
  }

  // test image -> readback_test (both layers), host-visible. Mode 3's second pass reads back into `buffer` instead.
  void G3CalibReadbackTest(VkCommandBuffer command, VkBuffer buffer = VK_NULL_HANDLE) {
    Device& d = S().vk;
    G3CalibJob& c = G().calib;
    if (!buffer) buffer = c.readback_test.buffer;
    const VkDeviceSize image_size = VkDeviceSize(c.w) * c.h * 4;
    VkImageMemoryBarrier to_source = ImageBarrier(c.test, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                                  VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &to_source);
    for (uint32_t l = 0; l < 2; ++l) {
      VkBufferImageCopy region{};
      region.bufferOffset = image_size * l;
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1};
      region.imageExtent = {c.w, c.h, 1};
      d.CmdCopyImageToBuffer(command, c.test, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
    }
    VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0,
                         nullptr, 0, nullptr);
  }

  // Ends `command` and submits it on xr_queue with the calibration fence, no wait (G3CalibStep polls the fence).
  bool G3CalibSubmit(VkCommandBuffer command, int stage, const char* what) {
    State& s = S();
    Device& d = s.vk;
    G3CalibJob& c = G().calib;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (d.EndCommandBuffer(command) != VK_SUCCESS || d.ResetFences(s.device, 1, &c.fence) != VK_SUCCESS ||
        d.QueueSubmit(s.xr_queue, 1, &submit, c.fence) != VK_SUCCESS) {
      QLOG(ANDROID_LOG_ERROR, "g3 calib: %s record / submit failed", what);
      return false;
    }
    c.stage = stage;
    c.submitted = G3Clock::now();
    return true;
  }

  // Submit 1: upload; the XR-1 blit (RecordGuestCopy, NEAREST at the ring extent: exactly its mode) of layer 0 (left)
  // and layer 1 (right twin) and their readback; the G3 pass "hw" into the test image and its readback. Mode 3: the
  // probe table upload first, and the probe pass instead of "hw" (push shift = {layer, W}).
  void G3CalibSubmitBlitHw() {
    State& s = S();
    Device& d = s.vk;
    G3CalibJob& c = G().calib;
    const bool srgb = g3_mode_ == kXrG3ModeSrgb;
    const uint32_t w = c.w, h = c.h;
    const VkDeviceSize image_size = VkDeviceSize(w) * h * 4;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkCommandBuffer c0 = c.commands[0];
    if (d.BeginCommandBuffer(c0, &begin) != VK_SUCCESS) {
      G3CalibFail("calib: blit + hw pass", false);
      return;
    }
    VkImageMemoryBarrier upload = ImageBarrier(c.src, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2);
    d.CmdPipelineBarrier(c0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &upload);
    if (srgb) G3CalibUploadTable(c0, kXrG3SrgbCand);
    VkBufferImageCopy regions[2] = {};
    for (uint32_t l = 0; l < 2; ++l) {
      regions[l].bufferOffset = VkDeviceSize(w) * h * 8 * l;
      regions[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1};
      regions[l].imageExtent = {w, h, 1};
    }
    d.CmdCopyBufferToImage(c0, c.staging.buffer, c.src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, regions);
    VkImageMemoryBarrier ready = ImageBarrier(c.src, VK_ACCESS_TRANSFER_WRITE_BIT,
                                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 2);
    d.CmdPipelineBarrier(c0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &ready);
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);  // RecordGuestCopy reads the ring extent
      RecordGuestCopy(c0, c.src, c.src, 1, w, h, c.blit[0], c.blit[1]);
    }
    VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    written.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    d.CmdPipelineBarrier(c0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &written, 0,
                         nullptr, 0, nullptr);
    for (uint32_t l = 0; l < 2; ++l) {
      VkBufferImageCopy region{};
      region.bufferOffset = image_size * l;
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {w, h, 1};
      d.CmdCopyImageToBuffer(c0, c.blit[l], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.readback_blit.buffer, 1, &region);
    }
    if (srgb) {
      G3Push probe;
      probe.shift[1] = int32_t(w);  // shift[0] = the layer (G3RecordPass)
      G3RecordPass(c0, c.test, c.test_view, c.src, 0, c.src, 1, c.sets, kXrG3ConvProbe, probe, false, w, h);
    } else {
      G3RecordPass(c0, c.test, c.test_view, c.src, 0, c.src, 1, c.sets, kXrG3ConvHw, G3Push{}, false, w, h);
    }
    G3CalibReadbackTest(c0);
    if (!G3CalibSubmit(c0, kG3CalibBlitHw, srgb ? "blit + srgb probe" : "blit + hw")) {
      G3CalibFail(srgb ? "calib: blit + srgb probe pass" : "calib: blit + hw pass", false);
    }
  }

  // Mode 3 submit 2: the table upload (256 x 257), the srgb "hw" pass -> readback_test, the srgb "lut" pass ->
  // readback_blit (the blit bytes were consumed by the build). Between the two passes the readback's transfer reads
  // of the test image finish before the next pass's layout transition (an execution dependency chained into
  // G3RecordPass's barrier through FRAGMENT_SHADER).
  void G3CalibSubmitSrgb() {
    Device& d = S().vk;
    G3CalibJob& c = G().calib;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkCommandBuffer c1 = c.commands[1];
    if (d.BeginCommandBuffer(c1, &begin) != VK_SUCCESS) {
      G3CalibFail("calib: srgb passes", false);
      return;
    }
    G3CalibUploadTable(c1, kXrG3SrgbTableRows);
    G3RecordPass(c1, c.test, c.test_view, c.src, 0, c.src, 1, c.sets, kXrG3ConvHw, G3Push{}, false, c.w, c.h);
    G3CalibReadbackTest(c1);
    d.CmdPipelineBarrier(c1, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                         nullptr, 0, nullptr, 0, nullptr);
    G3RecordPass(c1, c.test, c.test_view, c.src, 0, c.src, 1, c.sets, kXrG3ConvLut, G3Push{}, false, c.w, c.h);
    G3CalibReadbackTest(c1, c.readback_blit.buffer);
    if (!G3CalibSubmit(c1, kG3CalibLut, "srgb hw + lut")) G3CalibFail("calib: srgb passes", false);
  }

  // Submit 2: the LUT upload and the G3 pass "lut" into the test image, readback.
  void G3CalibSubmitLut() {
    Device& d = S().vk;
    G3& g = G();
    G3CalibJob& c = g.calib;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkCommandBuffer c1 = c.commands[1];
    if (d.BeginCommandBuffer(c1, &begin) != VK_SUCCESS) {
      G3CalibFail("calib: lut pass", false);
      return;
    }
    VkImageMemoryBarrier upload = ImageBarrier(g.lut_image, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                               VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    d.CmdPipelineBarrier(c1, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &upload);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {256, 256, 1};
    d.CmdCopyBufferToImage(c1, c.lut_staging.buffer, g.lut_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkImageMemoryBarrier ready = ImageBarrier(g.lut_image, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    d.CmdPipelineBarrier(c1, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &ready);
    G3RecordPass(c1, c.test, c.test_view, c.src, 0, c.src, 1, c.sets, kXrG3ConvLut, G3Push{}, false, c.w, c.h);
    G3CalibReadbackTest(c1);
    if (!G3CalibSubmit(c1, kG3CalibLut, "lut")) G3CalibFail("calib: lut pass", false);
  }

  // The verdict (the GPU is done: both fences seen signalled, worker joined): log, objects destroyed, hw_ok / lut_ok,
  // calibrated.
  void G3CalibFinish() {
    G3& g = G();
    G3CalibJob& c = g.calib;
    const XrG3Calib& calib = *c.calib;
    const XrG3CalibMatch hw = c.hw;
    const XrG3CalibMatch lut = c.lut;
    const uint32_t w = c.w, h = c.h;
    const bool pos_ok = XrG3CalibPositionIndependent(calib);
    const bool srgb = g3_mode_ == kXrG3ModeSrgb;
    const bool hw_ok = pos_ok && calib.min_seen > 0 && hw.all();
    // Mode 3: every value must match (no NaN-only exception as in mode 2).
    const bool lut_ok = pos_ok && calib.min_seen > 0 && (lut.all() || (!srgb && lut.all_but_nan()));
    const double ms = std::chrono::duration<double, std::milli>(G3Clock::now() - c.t0).count();
    // Mode 3: "g3 calib srgb WxH: ..." (the srgb converters through the SRGB attachment; same fields and verdicts)
    QLOG(ANDROID_LOG_WARN,
         "%s %ux%u: hw==blit %u/65536 (c0..c3 %u %u %u %u) pos_ok=%d min_seen=%u, lut==blit %u/65536 (c0..c3 "
         "%u %u %u %u, nan-only %u %u %u %u), lut channels equal: %s -> hw %s lut %s (%.0f ms, XR loop not blocked)",
         g3_mode_ == kXrG3ModeSrgb ? "g3 calib srgb" : "g3 calib", w, h, std::min({hw.matched[0], hw.matched[1], hw.matched[2], hw.matched[3]}), hw.matched[0], hw.matched[1],
         hw.matched[2], hw.matched[3], int(pos_ok), calib.min_seen,
         std::min({lut.matched[0], lut.matched[1], lut.matched[2], lut.matched[3]}), lut.matched[0], lut.matched[1],
         lut.matched[2], lut.matched[3], lut.nan_only[0], lut.nan_only[1], lut.nan_only[2], lut.nan_only[3],
         XrG3CalibChannelsEqual(calib) ? "yes" : "no", hw_ok ? "ok" : "NO", lut_ok ? "ok" : "NO", ms);
    for (uint32_t i = 0; i < calib.first_conflict_count; ++i) {
      QLOG(ANDROID_LOG_WARN, "g3 calib: blit position-dependent: half 0x%04x channel %u",
           calib.first_conflict[i] & 0xFFFFu, calib.first_conflict[i] >> 16);
    }
    for (uint32_t i = 0; i < hw.first_count; ++i) {
      const uint32_t half = hw.first[i] & 0xFFFFu, ch = hw.first[i] >> 16;
      QLOG(ANDROID_LOG_WARN, "g3 calib: hw mismatch half 0x%04x channel %u at (%u,%u) layer %u: blit %u", half, ch,
           hw.first_x[i], hw.first_y[i], hw.first_layer[i], calib.lut[ch][half]);
    }
    for (uint32_t i = 0; i < lut.first_count; ++i) {
      const uint32_t half = lut.first[i] & 0xFFFFu, ch = lut.first[i] >> 16;
      QLOG(ANDROID_LOG_WARN, "g3 calib: lut mismatch half 0x%04x channel %u at (%u,%u) layer %u: blit %u%s", half, ch,
           lut.first_x[i], lut.first_y[i], lut.first_layer[i], calib.lut[ch][half],
           XrG3HalfIsNan(uint16_t(half)) ? " (NaN)" : "");
    }
    if (!lut.all() && lut.all_but_nan()) {
      if (srgb) {
        QLOG(ANDROID_LOG_WARN, "g3 calib srgb: lut differs from the blit on NaN patterns only (mode 3: not accepted)");
      } else {
        QLOG(ANDROID_LOG_WARN, "g3 calib: lut differs from the blit on NaN patterns only (accepted; the frame oracle decides)");
      }
    }
    G3CalibDestroyObjects();  // both fences seen signalled, worker joined (also frees `calib`)
    c.stage = kG3CalibDone;
    g.hw_ok.store(hw_ok, std::memory_order_release);
    g.lut_ok.store(lut_ok, std::memory_order_release);
    if (!pos_ok) {
      G3Fail("calib: blit position-dependent");
      return;
    }
    if (!hw_ok && !lut_ok) {
      G3Fail("calib: neither hw nor lut equals the blit");
      return;
    }
    g.calibrated.store(true, std::memory_order_release);
  }

  // Mode 3, after the probe build (worker joined): the table lines; false = not chosen (unreachable / conflict /
  // a probe candidate never seen / not increasing).
  bool G3CalibSrgbTableReport() {
    G3& g = G();
    G3CalibJob& c = g.calib;
    const XrG3SrgbProbe& p = *c.probe;
    const bool ok = p.ok();
    if (ok) XrG3SrgbFillValue(p.table, g.srgb_fill);  // controls 5 / 6 clear through the table
    QLOG(ANDROID_LOG_WARN,
         "g3 srgb table %ux%u: cand %u/byte min_seen %u, fixes %u/1024 (c0..c3 %u %u %u %u) unreachable %u conflicts "
         "%u tight %u min_run %d..%d monotone %d -> %s",
         c.w, c.h, kXrG3SrgbCand, p.min_seen, p.total_fixes(), p.fixes[0], p.fixes[1], p.fixes[2], p.fixes[3],
         p.unreachable, p.conflicts, p.tight, p.run_lo, p.run_hi, int(p.monotone), ok ? "ok" : "NO");
    for (uint32_t i = 0; i < p.note_count; ++i) {
      const XrG3SrgbNote& n = p.notes[i];
      if (n.unreachable) {
        QLOG(ANDROID_LOG_WARN, "g3 srgb unreachable c=%u b=%u (decode %a -> hw %u)", n.c, n.b, double(n.f0), n.hw);
      } else {
        QLOG(ANDROID_LOG_WARN, "g3 srgb fix c=%u b=%u k=%u f=%a (decode %a -> hw %u)", n.c, n.b, n.k, double(n.f),
             double(n.f0), n.hw);
      }
    }
    if (!ok) {  // the blit diagnostics too (G3CalibFinish is not reached when the table fails)
      const XrG3Calib& calib = *c.calib;
      QLOG(ANDROID_LOG_WARN, "g3 calib srgb %ux%u: blit pos_ok=%d min_seen=%u (table failed: no converter pass)",
           c.w, c.h, int(XrG3CalibPositionIndependent(calib)), calib.min_seen);
    }
    if (ok && (p.pick[0][0] | p.pick[1][0] | p.pick[2][0] | p.pick[3][0] | p.pick[0][255] | p.pick[1][255] |
               p.pick[2][255] | p.pick[3][255])) {
      QLOG(ANDROID_LOG_WARN, "g3 srgb table: a fix at b 0 / 255 (controls 5 / 6 clear %a %a %a %a)",
           double(g.srgb_fill[0]), double(g.srgb_fill[1]), double(g.srgb_fill[2]), double(g.srgb_fill[3]));
    }
    return ok;
  }

  void G3CalibStep() {
    State& s = S();
    G3CalibJob& c = G().calib;
    G3CalibJob* job = &c;
    const bool srgb = g3_mode_ == kXrG3ModeSrgb;
    switch (c.stage) {
      case kG3CalibPattern:
      case kG3CalibBuildHw:
      case kG3CalibCompare: {
        if (!c.worker_done.load(std::memory_order_acquire)) return;
        G3CalibJoinWorker();
        if (c.stage == kG3CalibPattern) {
          G3CalibSubmitBlitHw();
        } else if (c.stage == kG3CalibBuildHw) {
          if (!srgb) {
            G3CalibSubmitLut();
          } else if (!G3CalibSrgbTableReport()) {
            G3CalibFail("calib: srgb table", false);  // the GPU is done (fence seen), worker joined
          } else {
            G3CalibSubmitSrgb();
          }
        } else {
          G3CalibFinish();
        }
        return;
      }
      case kG3CalibBlitHw:
      case kG3CalibLut: {
        const VkResult status = s.vk.GetFenceStatus(s.device, c.fence);
        const bool hw_stage = c.stage == kG3CalibBlitHw;
        if (status == VK_SUCCESS && srgb) {
          if (hw_stage) {
            G3CalibRunWorker(kG3CalibBuildHw, [job]() {
              const VkDeviceSize image_size = VkDeviceSize(job->w) * job->h * 4;
              const auto* blit = static_cast<const uint8_t*>(job->readback_blit.mapped);
              const auto* test = static_cast<const uint8_t*>(job->readback_test.mapped);
              const uint8_t* blit_layers[2] = {blit, blit + image_size};
              const uint8_t* test_layers[2] = {test, test + image_size};
              XrG3CalibBuild(blit_layers, job->w, job->h, job->calib.get());
              XrG3SrgbProbeBuild(test_layers, job->w, job->h, job->probe.get());
              if (job->probe->ok()) {
                XrG3SrgbCompose(*job->calib, job->probe->table, static_cast<float*>(job->lut_staging.mapped));
              }
            });
          } else {
            G3CalibRunWorker(kG3CalibCompare, [job]() {
              const VkDeviceSize image_size = VkDeviceSize(job->w) * job->h * 4;
              const auto* hw = static_cast<const uint8_t*>(job->readback_test.mapped);
              const auto* lut = static_cast<const uint8_t*>(job->readback_blit.mapped);
              const uint8_t* hw_layers[2] = {hw, hw + image_size};
              const uint8_t* lut_layers[2] = {lut, lut + image_size};
              job->hw = XrG3CalibCompare(hw_layers, job->w, job->h, job->calib.get());
              job->lut = XrG3CalibCompare(lut_layers, job->w, job->h, job->calib.get());
            });
          }
        } else if (status == VK_SUCCESS) {
          if (hw_stage) {
            G3CalibRunWorker(kG3CalibBuildHw, [job]() {
              const VkDeviceSize image_size = VkDeviceSize(job->w) * job->h * 4;
              const auto* blit = static_cast<const uint8_t*>(job->readback_blit.mapped);
              const auto* test = static_cast<const uint8_t*>(job->readback_test.mapped);
              const uint8_t* blit_layers[2] = {blit, blit + image_size};
              const uint8_t* test_layers[2] = {test, test + image_size};
              XrG3CalibBuild(blit_layers, job->w, job->h, job->calib.get());
              job->hw = XrG3CalibCompare(test_layers, job->w, job->h, job->calib.get());
              auto* bytes = static_cast<uint8_t*>(job->lut_staging.mapped);
              for (uint32_t half = 0; half < kXrG3HalfCount; ++half)
                for (uint32_t ch = 0; ch < 4; ++ch) bytes[size_t(half) * 4 + ch] = job->calib->lut[ch][half];
            });
          } else {
            G3CalibRunWorker(kG3CalibCompare, [job]() {
              const VkDeviceSize image_size = VkDeviceSize(job->w) * job->h * 4;
              const auto* test = static_cast<const uint8_t*>(job->readback_test.mapped);
              const uint8_t* test_layers[2] = {test, test + image_size};
              job->lut = XrG3CalibCompare(test_layers, job->w, job->h, job->calib.get());
            });
          }
        } else if (status != VK_NOT_READY || G3Clock::now() - c.submitted > std::chrono::seconds(2)) {
          QLOG(ANDROID_LOG_ERROR,
               "g3 calib: %s did not finish in 2 s (fence %d); objects kept until the device is destroyed",
               hw_stage ? (srgb ? "blit + srgb probe" : "blit + hw") : (srgb ? "srgb hw + lut" : "lut"), int(status));
          if (srgb) {
            G3CalibFail(hw_stage ? "calib: blit + srgb probe pass did not finish" : "calib: srgb passes did not finish",
                        true);
          } else {
            G3CalibFail(hw_stage ? "calib: blit + hw pass did not finish" : "calib: lut pass did not finish", true);
          }
        }
        return;
      }
      default:
        return;
    }
  }

  // ---- mode 2 (mode 3 once live), the frame (4.2 steps 0, 2, 3) ----
  // Newest kReady ring slot newer than shown_serial_ (0 = none); ring_mutex, UpdateFinishedWrites first.
  // Also keeps those serials, so a release counts ring_skipped without taking ring_mutex again.
  uint64_t G3PeekNewestReady() {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    UpdateFinishedWrites();
    uint64_t newest = 0;
    g3_ready_count_ = 0;
    for (const Slot& slot : s.slots) {
      if (slot.state == kReady && slot.serial > shown_serial_) {
        newest = std::max(newest, slot.serial);
        if (g3_ready_count_ < kSlots) g3_ready_serials_[g3_ready_count_++] = slot.serial;
      }
    }
    return newest;
  }

  void G3NoteShown(uint64_t serial) {
    if (!g3_order_.Released(serial)) ++g3c_.order_bad;
  }

  // The rule of the ring path: a pose replaces the shown one when valid (or nothing valid is shown).
  static HeadPose G3PoseAfter(const HeadPose& shown, const HeadPose& pose) {
    return (pose.valid || !shown.valid) ? pose : shown;
  }

  // The pose shown from this release on (the rule). The layer check is armed by the caller.
  void G3ShowPose(const HeadPose& pose) {
    if (pose.valid || !shown_pose_.valid) {
      shown_pose_ = pose;
    } else {
      S().poseless_kept.fetch_add(1, std::memory_order_relaxed);
      ++g3c_.poseless;
    }
    if (shown_pose_.valid) S().frames_with_pose.fetch_add(1, std::memory_order_relaxed);
  }

  // Layers built (Frame), once per checked release: the projection layer's pose (built from shown_pose_, i.e. from
  // the pose handed with the write) must equal the one recomputed from the independent source (10.3).
  void G3CheckLayerPose() {
    bool bad = false;
    if (g3_expect_) {
      g3_expect_ = false;
      bad = !PoseBitsEqual(shown_pose_, g3_expected_pose_);
      if (bad) ++g3c_.pose_bad;
    }
    if (g3_neg4_pending_) {  // judged on this frame also without an expectation (source gone: CONTROL_BLIND)
      const XrG3Verdict verdict = XrG3JudgePose(g3_neg4_valid_, g3_neg4_src_bad_ && bad);
      ++G().oracle.verdicts[verdict];
      QLOG(ANDROID_LOG_WARN,
           "xr-g3-oracle n=%u neg=4 pose verdict=%s (source found %d, pose_src_bad fired %d, pose_bad fired %d)",
           g3_neg4_n_, XrG3VerdictName(verdict), int(g3_neg4_valid_), int(g3_neg4_src_bad_), int(bad));
      g3_neg4_pending_ = false;
    }
  }

  void G3OracleNoRef(XrG3Target& t, const char* why) {
    G3Oracle& o = G().oracle;
    if (!t.oracle) return;
    ++o.verdicts[kXrG3NoRef];
    QLOG(ANDROID_LOG_WARN, "xr-g3-oracle n=%u serial=%llu neg=%u verdict=NOREF %s", t.oracle,
         (unsigned long long)t.serial, t.neg, why);
    t.oracle = 0;
    o.state.store(0, std::memory_order_release);
  }

  // The image the compositor gets (10.1 step 1-2): readback of both layers of this target's acquired index on the
  // XR queue (waits the write's timeline value: a no-op stall, formally orders the F/0 write), 50 ms CPU wait.
  bool G3OracleReadback(int ti) {
    State& s = S();
    Device& d = s.vk;
    G3& g = G();
    G3Oracle& o = g.oracle;
    XrG3Target& t = g.target[ti];
    const size_t images = G3ImagesPerSwapchain();
    const size_t key = size_t(ti) * images + t.index;
    if (!o.pool) {
      VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
      pool_info.queueFamilyIndex = s.family;
      VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
      if (d.CreateCommandPool(s.device, &pool_info, nullptr, &o.pool) != VK_SUCCESS ||
          d.CreateFence(s.device, &fence_info, nullptr, &o.fence) != VK_SUCCESS) {
        return false;
      }
      o.commands.assign(images * size_t(g.targets), VK_NULL_HANDLE);
    }
    if (key >= o.commands.size()) return false;
    if (!o.commands[key]) {
      VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      allocate.commandPool = o.pool;
      allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      allocate.commandBufferCount = 1;
      VkCommandBuffer command = VK_NULL_HANDLE;
      if (d.AllocateCommandBuffers(s.device, &allocate, &command) != VK_SUCCESS) return false;
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};  // flags 0: resubmitted
      d.BeginCommandBuffer(command, &begin);
      const VkImage image = G3Image(ti, t.index);
      VkImageMemoryBarrier to_source = ImageBarrier(image, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                                    VK_ACCESS_TRANSFER_READ_BIT,
                                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2);
      d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &to_source);
      const VkDeviceSize image_size = VkDeviceSize(g.width) * g.height * 4;
      for (uint32_t l = 0; l < 2; ++l) {
        VkBufferImageCopy region{};
        region.bufferOffset = image_size * l;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1};
        region.imageExtent = {g.width, g.height, 1};
        d.CmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.sw.buffer, 1, &region);
      }
      VkImageMemoryBarrier back = ImageBarrier(image, 0, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2);
      VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host,
                           0, nullptr, 1, &back);
      if (d.EndCommandBuffer(command) != VK_SUCCESS) return false;
      o.commands[key] = command;
    }
    const VkCommandBuffer command = o.commands[key];
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.waitSemaphoreValueCount = 1;
    timeline.pWaitSemaphoreValues = &t.g3_value;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = &timeline;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &g.timeline;
    submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (d.ResetFences(s.device, 1, &o.fence) != VK_SUCCESS ||
        d.QueueSubmit(s.xr_queue, 1, &submit, o.fence) != VK_SUCCESS) {
      return false;
    }
    o.rb_sc = ti;  // while this readback runs, (ti, index) is never armed
    o.rb_index = int64_t(t.index);
    // Only on oracle frames: our own work on the XR queue (priority 1.0), not the game.
    if (d.WaitForFences(s.device, 1, &o.fence, VK_TRUE, kG3OracleWaitNs) != VK_SUCCESS) {
      ++o.verdicts[kXrG3Timeout];
      QLOG(ANDROID_LOG_WARN, "xr-g3-oracle n=%u serial=%llu verdict=TIMEOUT (readback > 50 ms)", t.oracle,
           (unsigned long long)t.serial);
      t.oracle = 0;
      o.state.store(3, std::memory_order_release);  // drained when the fence signals
      return false;
    }
    return true;
  }

  void G3OracleDrain() {
    G3Oracle& o = G().oracle;
    if (o.state.load(std::memory_order_acquire) == 3 && o.fence &&
        S().vk.GetFenceStatus(S().device, o.fence) == VK_SUCCESS) {
      o.state.store(0, std::memory_order_release);
    }
  }

  // a timed-out readback (state 3) still on xr_queue; its image (o.rb_sc, o.rb_index) stays held.
  bool G3ReadbackPending() {
    G3Oracle& o = G().oracle;
    return o.state.load(std::memory_order_acquire) == 3 && o.fence &&
           S().vk.GetFenceStatus(S().device, o.fence) != VK_SUCCESS;
  }

  // Release of a written target as written (4.2 step 3, first case).
  void G3ReleaseWritten(int ti, bool* new_image) {
    G3& g = G();
    Xr& x = X();
    XrG3Target& t = g.target[ti];
    const bool sampled = t.oracle != 0;
    const uint32_t sample_n = t.oracle;
    const bool neg4 = sampled && t.neg == kXrG3NegPose;
    const bool readback = sampled && G3OracleReadback(ti);
    if (sampled && !readback && t.oracle) G3OracleNoRef(t, "(readback unavailable)");
    // Pose oracle, independent source (10.3): the tag of the same guest image, looked up now. Only with the oracle
    // on (pair_mutex is the game threads' lock; the XR thread takes it on no frame of a normal run).
    const bool pose_check = neg4 || REXCVAR_GET(gta4_quest_xr_g3_oracle) > 0;
    bool src_ok = false, src_bad = false;
    HeadPose src;  // HeadPose{} when the image had no tag at claim (g.pose[ti] is HeadPose{} then too)
    if (pose_check && t.guest_key) {
      if (!t.has_pose) {
        src_ok = true;  // no tag at claim: the expectation is the poseless_kept rule on HeadPose{}
      } else {
        uint64_t sequence = 0;
        const bool found = PoseFor(t.guest_key, &src, &sequence);
        if (!found || sequence != g.tag_sequence[ti]) {
          ++g3c_.pose_src_gone;
        } else {
          src_ok = true;
          if (!PoseBitsEqual(src, g.pose[ti])) {
            ++g3c_.pose_src_bad;
            src_bad = true;
          }
        }
      }
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    const XrResult released = x.ReleaseSwapchainImage(G3Swapchain(ti), &release);
    if (XR_FAILED(released)) {
      QLOG(ANDROID_LOG_ERROR, "g3: xrReleaseSwapchainImage failed: %d", released);
      last_failure_ = released;
    }
    // Ring frames this release skips over (from the snapshot of G3PeekNewestReady this frame).
    for (int k = 0; k < g3_ready_count_; ++k) {
      if (g3_ready_serials_[k] > shown_serial_ && g3_ready_serials_[k] < t.serial) ++g3c_.ring_skipped;
    }
    g3_ready_count_ = 0;
    shown_serial_ = t.serial;
    G3NoteShown(t.serial);
    const HeadPose before = shown_pose_;
    G3ShowPose(g.pose[ti]);
    // The layer check (G3CheckLayerPose after the layers are built): the pose recomputed from the source.
    g3_expect_ = src_ok;
    if (src_ok) g3_expected_pose_ = G3PoseAfter(before, src);
    if (neg4) {
      g3_neg4_pending_ = true;
      // valid when the (corrupted) handed pose is the one shown (rule) and the source still exists
      g3_neg4_valid_ = src_ok && t.has_pose && (g.pose[ti].valid || !before.valid);
      g3_neg4_src_bad_ = src_bad;
      g3_neg4_n_ = sample_n;
    }
    layer_swapchain_ = G3Swapchain(ti);
    has_image_ = true;
    *new_image = true;
    ++new_images_;
    ++g3c_.released;
    if (g.has_right[ti]) ++stereo_frames_;
    const uint32_t sample = t.oracle;
    t.oracle = 0;
    t.state.store(kXrG3None, std::memory_order_release);
    if (readback && sample) {
      G3Oracle& o = g.oracle;
      {
        std::lock_guard<std::mutex> lock(o.mutex);
        o.state.store(2, std::memory_order_release);
      }
      o.cv.notify_one();
    }
  }

  // XR-2 copy of ring slot `slot` into target ti's waited image, release at once (4.2 step 3 / 6).
  void G3CopyRelease(int ti, int slot, bool* new_image, bool overtaken) {
    State& s = S();
    G3& g = G();
    XrG3Target& t = g.target[ti];
    const HeadPose slot_pose = s.slots[slot].pose;
    const uint64_t serial = s.slots[slot].serial;
    // the copy's submit waits the timeline value the CPU last saw reached (0: no G3 write yet). Every G3 write into
    // this image, also one that came back armed through kWrittenToArmed or an earlier acquire, has a value <= it (all
    // signals are on F/0 in submission order), so the copy is formally ordered after them; no stall.
    const uint64_t wait_value = G3Signaled();
    XrTsXr2Finished();  // The previous copy's XR-2 pair (fence_ signalled: no copy in flight)
    const bool ok = SubmitCopy(slot, ti, t.index, wait_value);
    t.state.store(kXrG3None, std::memory_order_release);  // released by SubmitCopy either way (as today)
    if (!ok) {
      CopyRollback(slot);  // The slot and shown_serial_ back (the pair is not lost)
      return;
    }
    G3NoteShown(serial);
    G3ShowPose(slot_pose);
    g3_expect_ = false;  // a ring slot: no independent pose source at this point
    layer_swapchain_ = G3Swapchain(ti);
    has_image_ = true;
    *new_image = true;
    ++new_images_;
    if (overtaken) {
      ++g3c_.overtaken;
    } else {
      ++g3c_.copies;
    }
  }

  void G3FrameImages(bool* new_image, bool* copy_busy_out) {
    State& s = S();
    Device& d = s.vk;
    G3& g = G();
    bool copy_busy = false;
    if (copy_pending_) {
      if (d.GetFenceStatus(s.device, fence_) == VK_SUCCESS) {
        copy_pending_ = false;
        if (copy_slot_ >= 0) {
          ReturnSlot(copy_slot_);
          copy_slot_ = -1;
        }
      } else {
        copy_busy = true;
        ++copy_busy_frames_;
      }
    }
    *copy_busy_out = copy_busy;
    G3OracleDrain();
    // Step 0: the XR thread makes the swapchain(s) itself once the ring exists.
    if (swapchain_ == XR_NULL_HANDLE && !failed_) {
      uint32_t w = 0, h = 0;
      uint64_t generation = 0;
      {
        std::lock_guard<std::mutex> lock(s.ring_mutex);
        w = s.width;
        h = s.height;
        generation = s.ring_generation;
      }
      if (!w) {
        ++take_none_;
        return;
      }
      ring_width_ = w;
      ring_height_ = h;
      ring_generation_ = generation;
      if (!CreateSwapchain(w, h)) {
        failed_ = true;
        return;
      }
      layer_swapchain_ = swapchain_;
    }
    if (failed_ || swapchain_ == XR_NULL_HANDLE) return;
    ++g3c_.xr_frames;
    XrG3View v[kXrG3MaxTargets];
    uint64_t done = 0, oldest = 0;
    bool done_read = false;
    // (after G3OracleDrain: state 3 here = the timed-out readback still runs)
    const bool readback_pending = g.oracle.state.load(std::memory_order_acquire) == 3;
    for (int i = 0; i < g.targets; ++i) {
      XrG3Target& t = g.target[i];
      v[i].state = t.state.load(std::memory_order_acquire);
      if (v[i].state == kXrG3Written) {
        if (!done_read) {
          done = G3Signaled();
          done_read = true;
        }
        v[i].serial = t.serial;
        v[i].signaled = done >= t.g3_value;
        if (v[i].signaled) {
          AtomicMaxU64(s.copy_done_ticket, t.ticket);
        } else if (!oldest || t.written_ns < oldest) {
          oldest = t.written_ns;
        }
      } else if (v[i].state == kXrG3Held) {
        v[i].held_free = XrG3HeldFree(copy_pending_, readback_pending, g.oracle.rb_sc, g.oracle.rb_index, i, t.index);
      } else if (v[i].state == kXrG3Armed) {
        v[i].arm_seq = t.arm_seq.load(std::memory_order_relaxed);
      }
    }
    // Stuck signal (12): suspend claims, log, fail the session past 2 s / 3 episodes per window.
    const uint64_t now = G3NowNs();
    const XrG3Stuck::Event stuck = g3_stuck_.Observe(now, oldest);
    if (stuck.new_stuck) {
      ++g3c_.stuck;
      int index = -1;
      for (int i = 0; i < g.targets; ++i) {
        if (v[i].state == kXrG3Written && !v[i].signaled && g.target[i].written_ns == oldest) index = int(g.target[i].index);
      }
      QLOG(ANDROID_LOG_WARN, "g3 stuck index %d age %.0f ms: claims suspended", index, double(stuck.age_ns) * 1e-6);
    }
    if (stuck.failed_now) G3Fail("stuck signal (> 2 s or 3 episodes in 5 s)");
    g.suspend.store(g3_stuck_.Suspended(now), std::memory_order_release);
    const uint64_t ring_newest = G3PeekNewestReady();
    const XrG3Plan plan = XrG3Decide(v, g.targets, shown_serial_, ring_newest, copy_busy);
    g3c_.late += plan.late;
    g3c_.defer += plan.defer;
    g3c_.stale += plan.stale;
    g3c_.wait_arm += plan.wait_arm;
    for (int i = 0; i < g.targets; ++i) {
      if (plan.side[i] == kXrG3KeepState || i == plan.target) continue;
      XrG3Target& t = g.target[i];
      if (plan.side[i] == kXrG3WrittenToArmed) G3OracleNoRef(t, "stale");
      t.arm_seq.store(++g.arm_seq, std::memory_order_relaxed);
      t.state.store(kXrG3Armed, std::memory_order_release);
    }
    if (plan.action == kXrG3ActNone) {
      if (!ring_newest && plan.late == 0) ++take_none_;
      return;
    }
    const int ti = plan.target;
    XrG3Target& t = g.target[ti];
    switch (plan.action) {
      case kXrG3ActRelease:
        G3ReleaseWritten(ti, new_image);
        break;
      case kXrG3ActOvertake: {
        const int slot = TakeNewestSlot(plan.ring_min_serial);
        if (slot < 0) {
          G3ReleaseWritten(ti, new_image);
          break;
        }
        G3OracleNoRef(t, "overtaken");
        G3CopyRelease(ti, slot, new_image, true);
        break;
      }
      case kXrG3ActCopy: {
        if (v[ti].state == kXrG3Armed) {
          uint32_t expected = kXrG3Armed;
          if (!t.state.compare_exchange_strong(expected, kXrG3None, std::memory_order_acq_rel)) {
            ++g3c_.defer;  // the presenter claimed it first
            break;
          }
        } else {
          if (v[ti].state == kXrG3Written) G3OracleNoRef(t, "stale");
          t.state.store(kXrG3None, std::memory_order_relaxed);  // XR-owned (held_free / stale)
        }
        const int slot = TakeNewestSlot(plan.ring_min_serial);
        if (slot < 0) {
          t.arm_seq.store(++g.arm_seq, std::memory_order_relaxed);
          t.state.store(kXrG3Armed, std::memory_order_release);
          break;
        }
        G3CopyRelease(ti, slot, new_image, false);
        break;
      }
      default:
        break;
    }
  }

  // ---- teardown (4.5): before DeviceWaitIdle / xrDestroySwapchain ----
  // the result is only logged; Destroy always goes on to DeviceWaitIdle and destroys the swapchains and the session.
  // The old "leak" kept the XrSession alive while BeforeDestroyDevice destroyed its VkDevice (UB, not a leak) and
  // protected nothing: DeviceWaitIdle waits for the GPU anyway. The bounded waits stay: a claim is waited up to 2 s
  // (the presenter between BeginGuestCopy and EndGuestCopy records ~8 ms at most; a longer claim means it is blocked,
  // and destroying is then no worse than never returning), the timeline 1 s.
  bool G3Retire() {
    State& s = S();
    G3& g = G();
    G3OracleStop();
    G3CalibJoinWorker();  // CPU only (it reads the calibration buffers, which outlive it until device destruction)
    g.retire.store(true, std::memory_order_release);
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    bool all = false;
    while (!(all = XrG3RetirePass(g.target, g.targets))) {
      if (Clock::now() - start > std::chrono::milliseconds(2000)) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    bool timeline_ok = true;
    const uint64_t issued = g.issued.load(std::memory_order_acquire);
    if (g.timeline && issued && g.fn.WaitSemaphores) {
      VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
      wait.semaphoreCount = 1;
      wait.pSemaphores = &g.timeline;
      wait.pValues = &issued;
      timeline_ok = g.fn.WaitSemaphores(s.device, &wait, 1000000000ull) == VK_SUCCESS;
    }
    const bool ok = all && timeline_ok;
    if (!ok) {
      QLOG(ANDROID_LOG_ERROR, "g3 retire timeout (%s): going on with DeviceWaitIdle and the normal teardown",
           all ? "timeline" : "presenter still claimed");
    } else {
      QLOG(ANDROID_LOG_WARN, "g3 retire ok (issued %llu)", (unsigned long long)issued);
    }
    return ok;
  }

  // "; g3 ..." tail of the "XR present" line (mode >= 1); windows reset.
  std::string G3Report() {
    if (g3_mode_ == 0) return std::string();
    State& s = S();
    G3& g = G();
    XrG3Counters c = g3c_;
    double record_ms = 0.0, submit_ms = 0.0;
    char ts[200] = {};
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      c.applied = g.pc.applied;
      for (uint32_t i = 0; i < kXrG3MissCount; ++i) c.miss[i] = g.pc.miss[i];
      c.submit_failed = g.pc.submit_failed;
      c.signal_failed = g.pc.signal_failed;
      c.records = g.pc.records;
      c.cache_resets = g.pc.cache_resets;
      record_ms = g.record_ms;
      submit_ms = g.submit_ms;
      g.pc = XrG3Counters{};
      g.record_ms = g.submit_ms = 0.0;
      XrTsPairs& pairs = XrTsG3();
      if (pairs.pool) {
        XrTsFormat(ts, sizeof(ts), "g3ts", pairs.window);
        pairs.window.Reset();
        // Logcat cuts the XR present line at ~1 KB and g3ts sits at its end (lost); its own line too.
        if (ts[0]) QLOG(ANDROID_LOG_WARN, "g3ts line: %s", ts);
      }
    }
    for (uint32_t i = 0; i < kXrG3VerdictCount; ++i) c.verdicts[i] = g.oracle.verdicts[i].exchange(0);
    char text[1400] = {};
    XrG3Format(text, sizeof(text), g3_mode_, XrG3Writes(g3_mode_) ? g.targets : 0,
               g.hw_ok.load() || g.lut_ok.load()
                   ? XrG3ChooseConv(REXCVAR_GET(gta4_quest_xr_g3_conv), g.hw_ok.load(), g.lut_ok.load()).conv
                   : kXrG3ConvNone,
               REXCVAR_GET(gta4_quest_xr_g3), g.failed.load(), c);
    g3c_ = XrG3Counters{};
    char tail[260] = {};
    const bool failed = g.failed.load(std::memory_order_acquire);
    std::snprintf(tail, sizeof(tail), "; g3 cpu record %.3f submit %.3f ms/write%s%s%s%s",
                  c.records ? record_ms / c.records : 0.0, c.applied ? submit_ms / c.applied : 0.0,
                  "",
                  failed ? " failed: " : "", failed ? g.failed_why.load(std::memory_order_acquire) : "",
                  ts[0] ? "; " : "");
    // The live status goes right after "targets N": logcat cuts the line at ~1 KB, and the run lost the " srgb
    // live" token at the end of the tail (the cnt gate failed while mode 3 was live).
    std::string head(text);
    if (g3_mode_ == kXrG3ModeSrgb) {
      const size_t at = head.find(" conv ");
      head.insert(at == std::string::npos ? head.size() : at,
                  g3_live_ ? " srgb live" : " srgb not live (today's copy path)");
    }
    return std::string("; ") + head + tail + ts;
  }
