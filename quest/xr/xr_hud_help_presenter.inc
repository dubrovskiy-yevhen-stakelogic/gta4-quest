// HUD-HELP 1219 (quest/xr/quest_hud.h "HUD-HELP 1219"): the XR thread's part of HELP ONLY and the help / subtitle
// panels. Included inside class Presenter (quest_xr.cpp) after xr_hud_presenter.inc.
//
//  * HelpTick (HudTick, once a second): the rows (HUD ELEMENTS, HELP TEXT, SUBTITLES, HELP POSITION) / props, the two
//    capture boxes in the right eye's window (quest_hud.h PartBoxPx), published to the game side with the frame size and
//    the max scale (g_part_*; g_help_only).
//  * HelpCopy (SubmitCopy, after HudCopy; never on a check / capture copy, a D1 in-flight pick, in G3, in the theater
//    or with a ring that is not the swapchain's size): per part, while the game draws it (quest_hud.h DecidePart): (A)
//    the box of the right eye ring image -> the part's quad swapchain image (a raw byte copy) and
//    (D) the equally sized band next to the box -> the box of the right eye layer of the shown image (the cover). Each
//    is a command buffer recorded ONCE per (ring image, quad / target image, box) and reused (SIMULTANEOUS_USE): no
//    per-frame recording. The entries are never dropped (a box that comes back finds its buffers) and the box is HELD
//    in the theater / without an eye window (quest_hud.h PartBoxRule: the old whole-frame box of every pause / loading
//    screen re-allocated up to 36 buffers and 2-3 pauses reached the cap). At most kHelpCmdMax buffers per session; a
//    part whose buffer cannot be had (the cap / a Vulkan error) is OFF for the session (HelpFailPart: g_part_on 0, the
//    game lays it out IN VIEW again, never into an uncovered box).
//  * HelpLayers (Frame, after HudLayers): the panels' quads on the lazily followed head yaw (RDR1 HEAD rule), cropped
//    (imageRect) to the drawn bounds, opaque.
//  * "XR hud help" every 5 s with the HUD line (counters per part, gate, box, crop, scale, cache).

  static constexpr uint32_t kHelpScW[quest_hud::kParts] = {768, 1280};  // the quad swapchains (max box px)
  static constexpr uint32_t kHelpScH[quest_hud::kParts] = {320, 256};
  // kSlots ring images x (3 quad images + up to 6 colour targets: AppSW's two chains) per part, two boxes per part = 216
  static constexpr int kHelpCmdMax = quest_hud::HelpCmdBudget(2 * kSlots, 3, 6);  // (the ring image or the slot's cut-out)
  struct HelpPartState {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
    uint32_t index = 0;
    bool acquired = false, waited = false, failed = false;
    bool written = false;     // this copy recorded (A) into images[index]
    bool has_image = false;   // a submitted copy is in the swapchain
    int64_t image_run_ms = 0, copy_run_ms = 0;
    quest_hud::PxRect box, band;            // frame px (HelpTick)
    uint32_t box_ring_w = 0, box_ring_h = 0;  // the ring size `box` was computed for (PartBoxRule's hold)
    const char* fail_why = "";              // HelpFailPart's reason (the 5 s line)
    quest_hud::PxRect crop, copy_crop;      // box-relative px of the shown image / of this copy
    bool on = false;
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    // 5 s counters
    uint32_t copies = 0, covers = 0, shown = 0, skip_wait = 0, skip_cache = 0, skip_bounds = 0, gated = 0, clean = 0;
    bool last_shown = false;
  };
  HelpPartState help_[quest_hud::kParts];
  struct HelpCmd {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    int part = 0, stage = 0;  // 0 = A (box -> quad image), 1 = D (band -> target box)
    VkImage src = VK_NULL_HANDLE, src_left = VK_NULL_HANDLE, dst = VK_NULL_HANDLE;  // src_left: D only
    quest_hud::PxRect box, band;
    uint64_t ring_gen = 0, sc_gen = 0;
    int eye = 1;
  };
  std::vector<HelpCmd> help_cmds_;
  uint32_t help_cmd_allocated_ = 0, help_cmd_cold_ = 0, help_cmd_hits_ = 0, help_cmd_full_ = 0;
  uint32_t help_box_holds_ = 0, help_box_changes_ = 0;  // 5 s: HelpTick held the box (theater / no window) / a new box
  int help_elements_ = 1, help_panel_ = 1, help_sub_ = 0, help_size_deg_i_ = 3;
  // HELP CALIBRATION: the panel's place (rows; read every second, every frame while calibrating) and the sample
  // panel the menu shows there.
  quest_hud::HelpPlace help_place_;
  Overlay help_sample_;
  XrCompositionLayerQuad help_sample_quad_{XR_TYPE_COMPOSITION_LAYER_QUAD};
  bool help_sample_shown_ = false;
  int help_box_wh_[quest_hud::kParts][2] = {{576, 224}, {1088, 160}};
  int help_scale_pct_[quest_hud::kParts] = {100, 100};
  float help_ppd_[quest_hud::kParts] = {20.0f, 28.0f};
  quest_hud::HeadFollow help_follow_;
  int64_t help_any_shown_ms_ = 0;
  bool help_pending_ = false;

  static bool HelpSame(const quest_hud::PxRect& a, const quest_hud::PxRect& b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
  }
  static int HelpPropInt(const char* name, int fallback) {
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get(name, text) > 0 && text[0]) return std::atoi(text);
    return fallback;
  }
  void HelpReadPlace() {
    help_place_.x = menu::Setting("help_x", quest_hud::kHelpXDefault);
    help_place_.y = menu::Setting("help_y", quest_hud::kHelpYDefault);
    help_place_.size = menu::Setting("help_size", quest_hud::kHelpSizeDefault);
    help_place_.dist = menu::Setting("help_dist", quest_hud::kHelpDistDefault);
  }
  // The head's position and the lazily followed yaw the panels stand on. False: not located this frame.
  bool HelpHead(const XrFrameState& fs, int64_t now, quest_hud::V3* eye, float* yaw) {
    XrSpaceLocation view{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags kNeed = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (XR_FAILED(X().LocateSpace(view_, local_, fs.predictedDisplayTime, &view)) || (view.locationFlags & kNeed) != kNeed)
      return false;
    *eye = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
    const quest_hud::Q head_q{view.pose.orientation.x, view.pose.orientation.y, view.pose.orientation.z,
                              view.pose.orientation.w};
    *yaw = help_follow_.Step(quest_hud::HeadYaw(head_q), now);
    return true;
  }
  // HudTick (once a second), `mode` = HUD MODE as applied (0 CLASSIC: everything off), `radar` = the C7 minimap box.
  void HelpTick(int mode, const quest_hud::Box& radar) {
    help_elements_ = HelpPropInt("debug.gta4.vr_hud_elements", menu::Setting("hud_elements", 1)) == 1 ? 1 : 0;
    help_panel_ = HelpPropInt("debug.gta4.vr_hud_help_panel", menu::Setting("help_panel", 1)) == 1 ? 1 : 0;
    help_sub_ = HelpPropInt("debug.gta4.vr_hud_sub_panel", menu::Setting("sub_panel", 0)) == 1 ? 1 : 0;
    HelpReadPlace();
    help_size_deg_i_ = menu::Setting("hud_size2", quest_hud_inset::kSizeDefault);
    char text[PROP_VALUE_MAX] = {};
    int v[3];
    const char* box_props[quest_hud::kParts] = {"debug.gta4.vr_hud_help", "debug.gta4.vr_hud_sub"};
    const int defaults[quest_hud::kParts][3] = {{576, 224, 100}, {1088, 160, 100}};
    for (int p = 0; p < quest_hud::kParts; ++p) {
      help_box_wh_[p][0] = defaults[p][0];
      help_box_wh_[p][1] = defaults[p][1];
      help_scale_pct_[p] = defaults[p][2];
      if (__system_property_get(box_props[p], text) > 0) {
        const int n = HudParseInts(text, v, 3);
        if (n >= 1) help_box_wh_[p][0] = std::clamp(v[0], 96, int(kHelpScW[p]));
        if (n >= 2) help_box_wh_[p][1] = std::clamp(v[1], 32, int(kHelpScH[p]));
        if (n >= 3) help_scale_pct_[p] = std::clamp(v[2], 25, 200);
      }
    }
    help_ppd_[0] = 20.0f;
    help_ppd_[1] = 28.0f;
    if (__system_property_get("debug.gta4.vr_hud_help_ppd", text) > 0) {
      const int n = HudParseInts(text, v, 2);
      if (n >= 1) help_ppd_[0] = float(std::clamp(v[0], 5, 80));
      if (n >= 2) help_ppd_[1] = float(std::clamp(v[1], 5, 80));
    }
    const bool rdr1 = mode == 1;
    quest_hud::g_help_only.store(rdr1 && help_elements_ == 1 ? 1 : 0, std::memory_order_relaxed);
    const bool want[quest_hud::kParts] = {rdr1 && help_panel_ == 1, rdr1 && help_sub_ == 1};
    float window[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    const bool have_window = EyeWindow(hud_eye_, window);
    const quest_hud::Box win = have_window ? quest_hud::Box{window[0], window[1], window[2], window[3]}
                                           : quest_hud::Box{0.0f, 0.0f, 1.0f, 1.0f};
    // HelpCopy's frame conditions: a box only where the copy + cover can run at all
    const bool usable = g3_mode_ == 0 && ring_width_ == swapchain_width_ && ring_height_ == swapchain_height_;
    const bool theater = TheaterOn();
    int any = 0;
    for (int p = 0; p < quest_hud::kParts; ++p) {
      HelpPartState& h = help_[p];
      quest_hud::PxRect box, band;
      switch (quest_hud::PartBoxRule(want[p], h.failed, usable, ring_width_, ring_height_, theater, have_window, h.box,
                                     h.box_ring_w, h.box_ring_h)) {
        case quest_hud::kBoxHold:
          box = h.box;
          band = h.band;
          ++help_box_holds_;
          break;
        case quest_hud::kBoxCompute:
          box = quest_hud::PartBoxPx(p, ring_width_, ring_height_, win, radar, help_box_wh_[p][0], help_box_wh_[p][1]);
          band = quest_hud::PartCoverBand(p, box, ring_height_);
          if (band.w <= 0) box = band = {};
          break;
        default:
          break;
      }
      // the cached buffers stay in help_cmds_ (their key holds box + band): never dropped here
      if (box.w > 0 && !HelpSame(box, h.box)) ++help_box_changes_;
      h.box = box;
      h.band = band;
      h.box_ring_w = box.w > 0 ? ring_width_ : 0;
      h.box_ring_h = box.w > 0 ? ring_height_ : 0;
      h.on = box.w > 0;
      const quest_hud::Box nb = quest_hud::PxToBox(box, ring_width_, ring_height_);
      quest_hud::g_part_box[p][0].store(nb.x0, std::memory_order_relaxed);
      quest_hud::g_part_box[p][1].store(nb.y0, std::memory_order_relaxed);
      quest_hud::g_part_box[p][2].store(nb.x1, std::memory_order_relaxed);
      quest_hud::g_part_box[p][3].store(nb.y1, std::memory_order_relaxed);
      quest_hud::g_part_scale[p].store(float(help_scale_pct_[p]) / 100.0f, std::memory_order_relaxed);
      quest_hud::g_part_on[p].store(h.on ? 1 : 0, std::memory_order_relaxed);
      any |= h.on ? 1 : 0;
    }
    quest_hud::g_part_frame[0].store(int(ring_width_), std::memory_order_relaxed);
    quest_hud::g_part_frame[1].store(int(ring_height_), std::memory_order_relaxed);
    quest_hud::g_any_part_on.store(any, std::memory_order_relaxed);
  }
  // A part whose copy / cover buffer cannot be had (HelpCmdFor null: the cap or a Vulkan error) is OFF for the session
  // at once: g_part_on 0 (the game lays the part out IN VIEW again from its next draw, never into a box that nothing
  // covers), no panel. Its cached buffers stay (pending ones are never reset; they go with the session's pool).
  void HelpFailPart(int p, const char* why) {
    HelpPartState& h = help_[p];
    if (h.failed) return;
    h.failed = true;
    h.fail_why = why;
    h.on = false;
    h.box = h.band = {};
    h.box_ring_w = h.box_ring_h = 0;
    for (int i = 0; i < 4; ++i) quest_hud::g_part_box[p][i].store(0.0f, std::memory_order_relaxed);
    quest_hud::g_part_on[p].store(0, std::memory_order_relaxed);
    int any = 0;
    for (const HelpPartState& o : help_) any |= o.on ? 1 : 0;
    quest_hud::g_any_part_on.store(any, std::memory_order_relaxed);
    QLOG(ANDROID_LOG_ERROR, "XR hud help: %s panel OFF this session (%s; cmds %u of %d, full %u)", quest_hud::PartName(p),
         why, help_cmd_allocated_, kHelpCmdMax, help_cmd_full_);
  }
  bool HelpEnsure(int p) {
    HelpPartState& h = help_[p];
    if (h.swapchain != XR_NULL_HANDLE) return true;
    if (h.failed) return false;
    Xr& x = X();
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = VK_FORMAT_R8G8B8A8_SRGB;  // as the eye swapchain: the ring's bytes are copied as they are
    info.sampleCount = 1;
    info.width = kHelpScW[p];
    info.height = kHelpScH[p];
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    if (XR_FAILED(x.CreateSwapchain(session_, &info, &h.swapchain))) {
      h.swapchain = XR_NULL_HANDLE;
      h.failed = true;
      h.fail_why = "swapchain";
      QLOG(ANDROID_LOG_ERROR, "XR hud help: the %s quad swapchain failed; no %s panel this session",
           quest_hud::PartName(p), quest_hud::PartName(p));
      return false;
    }
    uint32_t count = 0;
    x.EnumerateSwapchainImages(h.swapchain, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    x.EnumerateSwapchainImages(h.swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    for (const auto& image : images) h.images.push_back(image.image);
    if (h.images.empty()) {
      h.failed = true;
      h.fail_why = "swapchain";
      return false;
    }
    QLOG(ANDROID_LOG_WARN, "XR hud help: %s quad swapchain %ux%u (%u images), box %d,%d %dx%d", quest_hud::PartName(p),
         kHelpScW[p], kHelpScH[p], uint32_t(h.images.size()), h.box.x, h.box.y, h.box.w, h.box.h);
    return true;
  }
  // The cached buffer of (part, stage, src, dst, box); recorded on the first use (SIMULTANEOUS_USE: may be resubmitted
  // while a previous submit of it is pending). VK_NULL_HANDLE = the cap is reached / a Vulkan error.
  // `from`: the source rectangle (A: the box, or its place in the slot's cut-out; D: the band).
  VkCommandBuffer HelpCmdFor(int part, int stage, VkImage src, VkImage src_left, VkImage dst,
                             const quest_hud::PxRect& from) {
    const HelpPartState& h = help_[part];
    for (const HelpCmd& c : help_cmds_)
      if (c.part == part && c.stage == stage && c.src == src && c.src_left == src_left && c.dst == dst &&
          c.eye == hud_eye_ &&
          c.ring_gen == ring_generation_ && c.sc_gen == swapchain_generation_ &&
          HelpSame(c.box, h.box) && HelpSame(c.band, from)) {
        ++help_cmd_hits_;
        return c.cmd;
      }
    if (help_cmd_allocated_ >= uint32_t(kHelpCmdMax)) {
      ++help_cmd_full_;
      return VK_NULL_HANDLE;
    }
    if (h.box.w <= 0 || h.box.h <= 0 || uint32_t(h.box.w) > kHelpScW[part] || uint32_t(h.box.h) > kHelpScH[part])
      return VK_NULL_HANDLE;
    State& s = S();
    Device& d = s.vk;
    HelpCmd c;
    c.part = part, c.stage = stage, c.src = src, c.src_left = src_left, c.dst = dst, c.box = h.box, c.band = from, c.eye = hud_eye_;
    c.ring_gen = ring_generation_, c.sc_gen = swapchain_generation_;
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool = pool_;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    if (d.AllocateCommandBuffers(s.device, &info, &c.cmd) != VK_SUCCESS) {
      help_cmd_allocated_ = uint32_t(kHelpCmdMax);  // no retry storm
      return VK_NULL_HANDLE;
    }
    ++help_cmd_allocated_;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    if (d.BeginCommandBuffer(c.cmd, &begin) != VK_SUCCESS) return VK_NULL_HANDLE;
    constexpr VkPipelineStageFlags kT = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const auto barrier = [&](const VkImageMemoryBarrier& b, VkPipelineStageFlags from, VkPipelineStageFlags to) {
      d.CmdPipelineBarrier(c.cmd, from, to, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    if (stage == 0) {  // (A) the box of the ring image -> the quad image (0, 0)
      barrier(ImageBarrier(dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
              VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, kT);
      RawCopy(c.cmd, src, 0, {from.x, from.y, 0}, dst, 0, {0, 0, 0}, uint32_t(h.box.w), uint32_t(h.box.h));
      barrier(ImageBarrier(dst, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
              kT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    } else {  // (D) the band next to the box -> the box, in both eyes of the shown image (the cover)
      barrier(ImageBarrier(dst, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, 0),
              kT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kT);
      for (const uint32_t layer : {0u, 1u})
        RawCopy(c.cmd, layer ? src : src_left, 0, {from.x, from.y, 0}, dst, layer, {h.box.x, h.box.y, 0},
                uint32_t(h.box.w), uint32_t(h.box.h));
      barrier(ImageBarrier(dst, VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2, 0),
              kT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    if (d.EndCommandBuffer(c.cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    ++help_cmd_cold_;
    help_cmds_.push_back(c);
    return c.cmd;
  }

  // SubmitCopy, after HudCopy: appends up to `cap` command buffers to `out`; returns how many.
  uint32_t HelpCopy(VkImage source, VkImage source_right, VkImage target, bool check, bool capture, bool dl_inflight,
                    const Slot& slot, VkCommandBuffer* out, uint32_t cap) {
    if (!quest_hud::g_any_part_on.load(std::memory_order_relaxed) || !quest_hud::On()) return 0;
    if (check || capture || dl_inflight || TheaterOn() || g3_mode_ != 0 || ring_width_ != swapchain_width_ ||
        ring_height_ != swapchain_height_)
      return 0;
    const int64_t now = quest_hud::SteadyMs();
    const VkImage eye_src = hud_eye_ == 1 ? source_right : source;
    const quest_hud_clean::Frame& cut = slot.hud_frame;  // the box is out of the eye already (quest_hud_clean.h)
    Xr& x = X();
    uint32_t n = 0;
    for (int p = 0; p < quest_hud::kParts; ++p) {
      HelpPartState& h = help_[p];
      h.written = false;
      if (!h.on || h.failed) continue;
      const int64_t run = quest_hud::g_part_run_ms[p].load(std::memory_order_relaxed);
      quest_hud::PartGate g = quest_hud::DecidePart(now, quest_hud::g_part_drawn_ms[p].load(std::memory_order_relaxed),
                                                    run, h.has_image ? h.image_run_ms : 0, true);
      // the emitter has seen this part's vertices this session: a copy needs its fresh bounds (else the box may hold
      // the scene: a stamp without a drawn box)
      const bool emits_seen = quest_hud::g_part_emits[p].load(std::memory_order_relaxed) != 0;
      const quest_hud::Box bounds = quest_hud::ReadBounds(p, now);
      if (g.copy && emits_seen && !bounds.Valid()) {
        g.copy = false;
        ++h.skip_bounds;
      }
      if (!g.cover) {
        ++h.gated;
        continue;
      }
      quest_hud::PxRect from = h.box;
      VkImage from_image = eye_src;
      const bool clean = hud_eye_ == 1 && p == quest_hud::kPartHelp && slot.hud && cut.Has(quest_hud_clean::kHelp);
      if (clean) {
        const quest_hud_clean::Rect& b = cut.box[quest_hud_clean::kHelp];
        const quest_hud_clean::Rect a = quest_hud_clean::AtlasRect(quest_hud_clean::kHelp, b);
        from = {a.x, a.y, a.w, a.h};
        from_image = slot.hud;
        ++h.clean;
        if (!HelpSame(h.box, {b.x, b.y, b.w, b.h})) continue;  // the box has just changed: the next frame has the new one
      }
      if (n < cap && g.copy && HelpEnsure(p)) {
        if (!h.acquired) {
          XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
          if (XR_SUCCEEDED(x.AcquireSwapchainImage(h.swapchain, &acquire, &h.index))) {
            h.acquired = true;
            h.waited = false;
          }
        }
        if (h.acquired && !h.waited) {
          XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
          wait.timeout = 0;  // poll: never blocks the copy (not free = the panel keeps its last image)
          if (x.WaitSwapchainImage(h.swapchain, &wait) == XR_SUCCESS) h.waited = true;
        }
        if (h.acquired && h.waited && h.index < h.images.size()) {
          if (VkCommandBuffer a = HelpCmdFor(p, 0, from_image, VK_NULL_HANDLE, h.images[h.index], from)) {
            out[n++] = a;
            h.written = true;
            h.copy_run_ms = run;
            h.copy_crop = quest_hud::PartCrop(bounds, h.box, ring_width_, ring_height_, 4);
          } else {  // no quad copy can be had: the part goes OFF (a cover alone hides the message)
            ++h.skip_cache;
            HelpFailPart(p, help_cmd_allocated_ >= uint32_t(kHelpCmdMax) ? "copy_cap" : "copy_vk");
            continue;
          }
        } else {
          ++h.skip_wait;
        }
      }
      if (n < cap && !clean) {
        if (VkCommandBuffer dcmd = HelpCmdFor(p, 1, source_right, source, target, h.band)) {
          out[n++] = dcmd;
          ++h.covers;
        } else {  // no cover: the part goes OFF (never the help uncovered at native size in the eye)
          ++h.skip_cache;
          HelpFailPart(p, help_cmd_allocated_ >= uint32_t(kHelpCmdMax) ? "cover_cap" : "cover_vk");
        }
      }
    }
    help_pending_ = n > 0;
    return n;
  }
  // SubmitCopy, right before the colour release (with HudReleaseQuad): the written quad images go back to the runtime.
  void HelpReleaseQuads() {
    for (HelpPartState& h : help_) {
      if (!h.written || !h.acquired || !h.waited) continue;
      XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
      X().ReleaseSwapchainImage(h.swapchain, &release);
      h.acquired = h.waited = false;
    }
  }
  void HelpAfterSubmit(bool submitted) {
    if (!help_pending_) return;
    help_pending_ = false;
    HelpReleaseQuads();
    for (HelpPartState& h : help_) {
      if (!h.written) continue;
      h.written = false;
      if (!submitted) {  // the released image holds nothing defined: not shown until the next good copy
        h.has_image = false;
        continue;
      }
      h.has_image = true;
      h.image_run_ms = h.copy_run_ms;
      h.crop = h.copy_crop;
      ++h.copies;
    }
  }

  // Frame, after HudLayers: the panels.
  void HelpLayers(const XrFrameState& fs, const XrCompositionLayerBaseHeader** layers, uint32_t& count,
                  uint32_t capacity) {
    if (!quest_hud::On() || !fs.shouldRender || menu::Visible() || TheaterOn() ||
        !quest_hud::g_any_part_on.load(std::memory_order_relaxed))
      return;
    const int64_t now = quest_hud::SteadyMs();
    bool want[quest_hud::kParts] = {};
    bool any = false;
    for (int p = 0; p < quest_hud::kParts; ++p) {
      const HelpPartState& h = help_[p];
      if (!h.on || !h.has_image || h.swapchain == XR_NULL_HANDLE) continue;
      const int64_t run = quest_hud::g_part_run_ms[p].load(std::memory_order_relaxed);
      const quest_hud::PartGate g = quest_hud::DecidePart(now, quest_hud::g_part_drawn_ms[p].load(std::memory_order_relaxed),
                                                          run, h.image_run_ms, true);
      want[p] = g.show && h.image_run_ms == run;
      any = any || want[p];
    }
    if (!any) {
      if (now - help_any_shown_ms_ > 1500) help_follow_.Reset();  // a new message appears straight ahead
      for (HelpPartState& h : help_) h.last_shown = false;
      return;
    }
    help_any_shown_ms_ = now;
    quest_hud::V3 eye{};
    float yaw = 0.0f;
    if (!HelpHead(fs, now, &eye, &yaw)) return;
    float size_deg = quest_hud_inset::SizeDeg(help_size_deg_i_);
    if (!(size_deg >= 20.0f)) size_deg = 50.0f;  // FULL FRAME (0 deg) = the RDR1 MEDIUM 50
    for (int p = 0; p < quest_hud::kParts && count < capacity; ++p) {
      HelpPartState& h = help_[p];
      if (!want[p]) {
        h.last_shown = false;
        continue;
      }
      const bool is_help = p == quest_hud::kPartHelp;
      const quest_hud::Pose pose = is_help ? quest_hud::HelpPose(eye, yaw, help_place_)
                                           : quest_hud::PanelPose(eye, yaw, quest_hud::kSubPitchDeg);
      const quest_hud::PxRect crop = h.crop.w > 0 ? h.crop : quest_hud::PxRect{0, 0, h.box.w, h.box.h};
      const float width = is_help ? quest_hud::HelpWidth(crop.w, help_ppd_[p], help_place_)
                                  : quest_hud::PanelWidth(crop.w, help_ppd_[p], size_deg);
      if (!pose.valid || !(width > 0.0f)) continue;
      HudQuad(h.quad, local_, h.swapchain, crop.w, crop.h, pose, width, false);
      h.quad.subImage.imageRect.offset = {crop.x, crop.y};
      layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&h.quad);
      ++h.shown;
      if (!h.last_shown)
        QLOG(ANDROID_LOG_WARN, "XR hud help: %s panel SHOWN crop %d,%d %dx%d width %.3f m pitch %.0f yaw %.1f",
             quest_hud::PartName(p), crop.x, crop.y, crop.w, crop.h, width,
             is_help ? quest_hud::HelpYDeg(help_place_.y) : quest_hud::kSubPitchDeg, yaw * 57.29578f);
      h.last_shown = true;
    }
  }

  // Frame, after the VR menu's quad: while the menu is on a HELP UP/DOWN .. RESET row, a sample as wide as the widest
  // help box at the place the rows give (the same pose and width functions as the panel). Drawn over the menu; its text
  // repeats the values, so the row it may cover stays readable.
  void HelpSample(const XrFrameState& fs, const XrCompositionLayerBaseHeader** layers, uint32_t& count,
                  uint32_t capacity) {
    uint64_t generation = 0;
    if (!fs.shouldRender || count >= capacity || !menu::HelpCalibrating(&generation)) {
      if (help_sample_shown_) help_follow_.Reset();
      help_sample_shown_ = false;
      return;
    }
    HelpReadPlace();
    const std::vector<std::string> lines = {
        "HELP TEXT SAMPLE", std::string(quest_hud::HelpYNames()[std::clamp(help_place_.y, 0, quest_hud::kHelpYCount - 1)]),
        std::string(quest_hud::HelpXNames()[std::clamp(help_place_.x, 0, quest_hud::kHelpXCount - 1)]),
        "SIZE " + std::to_string(quest_hud::HelpSizePct(help_place_.size)) + " %   " +
            quest_hud::HelpDistNames()[std::clamp(help_place_.dist, 0, quest_hud::kHelpDistCount - 1)]};
    if (!help_sample_shown_) help_follow_.Reset();  // straight ahead, as a new message
    quest_hud::V3 eye{};
    float yaw = 0.0f;
    if (!HelpHead(fs, quest_hud::SteadyMs(), &eye, &yaw) || !UpdateOverlay(help_sample_, 640, 256, lines, generation))
      return;
    help_sample_shown_ = true;
    const quest_hud::Pose pose = quest_hud::HelpPose(eye, yaw, help_place_);
    const float width = quest_hud::HelpWidth(quest_hud::kHelpSamplePx, help_ppd_[0], help_place_);
    if (!pose.valid || !(width > 0.0f)) return;
    HudQuad(help_sample_quad_, local_, help_sample_.swapchain, int32_t(help_sample_.width), int32_t(help_sample_.height),
            pose, width, true);
    layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&help_sample_quad_);
  }

  std::string HelpLine() {
    char line[1536];  // HUD-STARS 1220: + the stars part
    int o = std::snprintf(line, sizeof(line),
                          "elements %s panel %d sub %d x %.0f y %.0f size %d dist %.1f hidden %llu | cmds %u cold %u hits %u full %u "
                          "hold %u new %u theater %d",
                          help_elements_ ? "HELP ONLY" : "ALL", help_panel_, help_sub_,
                          quest_hud::HelpXDeg(help_place_.x), quest_hud::HelpYDeg(help_place_.y),
                          quest_hud::HelpSizePct(help_place_.size), quest_hud::HelpDistM(help_place_.dist),
                          (unsigned long long)quest_hud::g_hidden_components.load(), help_cmd_allocated_,
                          help_cmd_cold_, help_cmd_hits_, help_cmd_full_, help_box_holds_, help_box_changes_,
                          TheaterOn() ? 1 : 0);
    const int64_t now = quest_hud::SteadyMs();
    for (int p = 0; p < quest_hud::kParts && o > 0 && o < int(sizeof(line)); ++p) {
      const HelpPartState& h = help_[p];
      o += std::snprintf(line + o, sizeof(line) - size_t(o),
                         " | %s on %d box %d,%d %dx%d crop %d,%d %dx%d scale %.2f draws %llu placed %llu emits %llu "
                         "outside %llu opaque %llu age %lld copies %u covers %u shown %u gated %u wait %u cache %u "
                         "bounds %u failed %s",
                         quest_hud::PartName(p), int(h.on), h.box.x, h.box.y, h.box.w, h.box.h, h.crop.x, h.crop.y,
                         h.crop.w, h.crop.h, quest_hud::g_part_last_scale[p].load(),
                         (unsigned long long)quest_hud::g_part_draws[p].load(),
                         (unsigned long long)quest_hud::g_part_placed[p].load(),
                         (unsigned long long)quest_hud::g_part_emits[p].load(),
                         (unsigned long long)quest_hud::g_part_outside[p].load(),
                         (unsigned long long)quest_hud::g_part_opaque[p].load(),
                         (long long)(now - quest_hud::g_part_drawn_ms[p].load()), h.copies, h.covers, h.shown,
                         h.gated, h.skip_wait, h.skip_cache, h.skip_bounds, h.failed ? h.fail_why : "0");
      if (p == quest_hud::kPartHelp && o > 0 && o < int(sizeof(line)))
        o += std::snprintf(line + o, sizeof(line) - size_t(o), " clean %u saved %u restored %u lost %u", h.clean,
                           HC().saved.exchange(0), HC().restored.exchange(0), HC().lost.exchange(0));
    }
    if (o > 0 && o < int(sizeof(line))) {  // HUD-STARS 1220 (quest_hud_stars.h): the wanted stars on the minimap
      namespace S = quest_hud_stars;
      const S::Params sp = S::ReadParams();
      const S::Rect e = S::ReadStarsBounds(S::g_bounds, now);
      std::snprintf(line + o, sizeof(line) - size_t(o),
                    " | stars on %d y %d h %d w %d draws %llu placed %llu guessed %llu in_view %llu emits %llu age %lld "
                    "extent %.4f,%.4f,%.4f,%.4f latch %u",
                    int(sp.on), sp.y_pm, sp.h_pm, sp.w_pm, (unsigned long long)S::g_draws.load(),
                    (unsigned long long)S::g_placed.load(), (unsigned long long)S::g_guessed.load(),
                    (unsigned long long)S::g_in_view.load(), (unsigned long long)S::g_emits.load(),
                    (long long)(now - S::g_emit_ms.load()), e.l, e.t, e.r, e.b, S::g_latch_changes.load());
    }
    return line;
  }
  void HelpReport() {
    QLOG(ANDROID_LOG_WARN, "XR hud help %s", HelpLine().c_str());
    help_cmd_cold_ = help_cmd_hits_ = help_cmd_full_ = 0;
    help_box_holds_ = help_box_changes_ = 0;
    for (HelpPartState& h : help_) h.copies = h.covers = h.shown = h.gated = h.skip_wait = h.skip_cache = h.skip_bounds = h.clean = 0;
  }
  // Session end (device idle): the swapchains; the command buffers go with pool_.
  void HelpDestroy() {
    for (HelpPartState& h : help_) {
      if (h.swapchain != XR_NULL_HANDLE) X().DestroySwapchain(h.swapchain);
      h = HelpPartState{};
    }
    help_cmds_.clear();
    help_cmd_allocated_ = 0;
    DestroyOverlay(help_sample_);
    help_sample_shown_ = false;
    help_follow_.Reset();
    help_pending_ = false;
  }
