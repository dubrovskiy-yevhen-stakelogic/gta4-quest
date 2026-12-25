  // ---- XRW: the XR thread's part (xr_win.inc; inside class Presenter) ----
  // XR-2 (ring slot -> swapchain layer) copies sticky(publish window U show window) + guard per layer. Off
  // (debug.gta4.xr_win_copy unset): SubmitCopy / Frame never call in here (one relaxed load), every key is {false}.
  XrwRect xrw_sticky2_[2] = {};  // the XR-2 sticky copy rects (layer 0, layer 1)
  XrwRect xrw_check2_[2] = {};   // the verdict rects of the last windowed XR-2 copy (need + guard; xr_check)
  bool xrw_check_win_ = false;   // this copy's xr_check is judged inside xrw_check2_
  XrwShownSrc xrw_shown_src_;    // what the swapchain image shown now was built from (show check)
  XrwStats xrw_st2_;
  uint32_t xrw_path2_[kXrwPathCount] = {};  // XR-2 full-path reasons (5 s window)
  uint32_t xrw_shown_ = 0, xrw_outside_ = 0, xrw_miss1_ = 0, xrw_quads_ = 0, xrw_quad_miss_ = 0;  // 5 s window

  // SubmitCopy (fence_ signalled, before the copy is recorded; only with xr_win_copy != 0): nullptr = the whole copy
  // (old path); else `copy` = the two layer rects (neg applied). Also notes the show windows for XR-1 (last_show) and
  // what this copy is built from (show check), whatever the XR-2 path.
  const XrwRect* XrwSwapchainPlan(int index, int sc, bool capture, XrwRect copy[2]) {
    XrwGlobal& w = XW();
    const Slot& slot = S().slots[index];
    const HeadPose& sp = slot.pose;
    XrwSwapIn in;
    in.mode = w.mode.load(std::memory_order_relaxed);
    in.capture = capture;
    in.other_target = sc != 0 || ring_width_ != swapchain_width_ || ring_height_ != swapchain_height_;
    // Frame's pose rule after this copy (shown_pose_ is updated from the slot right after CopyToSwapchain).
    in.project = XrWillProjectAfter(sp) && !TheaterOn();  // VR-HUD2 A: the theater shows the whole image (quad path)
    in.pub_valid = slot.xrw_pub_valid;
    in.guard = w.guard.load(std::memory_order_relaxed);
    in.neg = XrwNeg();
    in.width = ring_width_;
    in.height = ring_height_;
    for (int eye = 0; eye < 2; ++eye) {
      float f[4] = {};
      const bool ok = EyeWindow(eye, f);  // the window Frame gives this XR frame's imageRect right after
      in.show[eye] = XrwFromWindow(ok, f, swapchain_width_, swapchain_height_);
      in.pub[eye] = slot.xrw_pub_valid ? slot.xrw_pub[eye] : XrwFull(ring_width_, ring_height_);
      if (in.project) w.last_show[eye].store(XrwPack(in.show[eye]), std::memory_order_relaxed);
    }
    xrw_shown_src_.valid = true;
    xrw_shown_src_.xr1_win = slot.xrw_copied;
    xrw_shown_src_.has_right = slot.has_right;
    xrw_shown_src_.xr1[0] = slot.xrw_copy[0];
    xrw_shown_src_.xr1[1] = slot.xrw_copy[1];
    const XrwPlan plan = XrwPlanSwapchain(in, xrw_sticky2_);
    xrw_check_win_ = plan.path == kXrwPathWindow;
    xrw_shown_src_.xr2_win = xrw_check_win_;
    if (plan.path != kXrwPathWindow) {
      if (plan.path != kXrwPathOff) {
        ++xrw_st2_.full;
        ++xrw_path2_[plan.path];
      }
      return nullptr;
    }
    xrw_sticky2_[0] = plan.sticky[0];
    xrw_sticky2_[1] = plan.sticky[1];
    xrw_st2_.resnaps += plan.resnaps;
    for (int eye = 0; eye < 2; ++eye) {
      xrw_check2_[eye] = plan.check[eye];
      copy[eye] = plan.copy[eye];
      xrw_shown_src_.xr2[eye] = plan.copy[eye];
    }
    XrwAccount(xrw_st2_, copy, 2u, ring_width_, ring_height_);
    return copy;
  }
  // Frame's rule: the shown pose after a copy of a slot with pose `sp` (a poseless slot keeps the last pose).
  bool XrWillProjectAfter(const HeadPose& sp) const {
    return XrwWillProject(sp.valid, sp.render_tan_w, sp.render_tan_h, shown_pose_.valid, shown_pose_.render_tan_w,
                          shown_pose_.render_tan_h);
  }

  // Frame, projection branch, after the views are filled (XRW on): each layer's imageRect + guard must lie inside the
  // XR-2 copy rect (when windowed) and the shown slot's XR-1 copy rect (when windowed); a miss = older pixels shown.
  void XrwNoteShown(const XrCompositionLayerProjectionView* views) {
    const int guard = XW().guard.load(std::memory_order_relaxed);
    for (int eye = 0; eye < 2; ++eye) {
      const XrRect2Di& r = views[eye].subImage.imageRect;
      const XrwRect shown{r.offset.x, r.offset.y, r.offset.x + r.extent.width, r.offset.y + r.extent.height};
      ++xrw_shown_;
      const uint32_t miss = XrwShownMiss(xrw_shown_src_, eye, shown, guard, swapchain_width_, swapchain_height_);
      if (miss & kXrwMissXr2) ++xrw_outside_;
      if (miss & kXrwMissXr1) ++xrw_miss1_;
    }
  }
  // Frame, quad branch (XRW on): the quad shows the whole image, so no windowed copy may be behind it.
  void XrwNoteQuad() {
    ++xrw_quads_;
    if (XrwQuadMiss(xrw_shown_src_, swapchain_width_, swapchain_height_)) ++xrw_quad_miss_;
  }

  // Run's 5 s report (only with xr_win_copy != 0): one "XR win" line, the window counters reset.
  void XrwReport() {
    XrwGlobal& w = XW();
    char xr2[300] = {};
    XrwFormatStats(xr2, sizeof(xr2), "xr2", xrw_st2_);
    const std::string xr1 = XrwGuestReport();
    QLOG(ANDROID_LOG_WARN,
         "XR win: mode %u guard %d neg %d; %s; %s (capture %u, quad %u, target %u); shown %u outside %u xr1-miss %u "
         "quads %u quad-miss %u",
         w.mode.load(std::memory_order_relaxed), w.guard.load(std::memory_order_relaxed),
         w.neg.load(std::memory_order_relaxed), xr1.c_str(), xr2, xrw_path2_[kXrwPathCapture],
         xrw_path2_[kXrwPathQuad], xrw_path2_[kXrwPathTarget] + xrw_path2_[kXrwPathNoPub], xrw_shown_, xrw_outside_,
         xrw_miss1_, xrw_quads_, xrw_quad_miss_);
    const XrwRect keep[2] = {xrw_st2_.last[0], xrw_st2_.last[1]};
    xrw_st2_ = XrwStats{};
    xrw_st2_.last[0] = keep[0];
    xrw_st2_.last[1] = keep[1];
    for (uint32_t& n : xrw_path2_) n = 0;
    xrw_shown_ = xrw_outside_ = xrw_miss1_ = xrw_quads_ = xrw_quad_miss_ = 0;
  }
