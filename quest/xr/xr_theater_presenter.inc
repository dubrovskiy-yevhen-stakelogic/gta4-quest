  // ---- VR-HUD2 A: the RDR1 THEATER for the pause menu / loading screens (xr_theater_logic.h) ----
  // Included inside class Presenter (quest_xr.cpp). VR menu WORLD AND HUD > THEATER: OFF / RDR1 (default);
  // debug.gta4.vr_theater 0 / 1, when set, wins. While on:
  //  * Frame submits ONE opaque quad (RDR1 XrHarness.cpp:749-762: 2.56 m wide at 2.0 m, yaw-only, eye height, anchored
  //    once per session; re-anchored on the VR menu RECENTER / L3+R3 and on a runtime space change) instead of the
  //    projection layer: the black void around it is the compositor's; no HUD quads (as RDR1). The VR menu / FPS quads
  //    stay on top.
  //  * quest_theater::g_full_frames turns the eye windows off (EyeWindow false): whole frames are rendered and copied;
  //    the XRW XR-2 plan takes its quad path (full copy).
  //  * HudCopy does nothing (no radar capture / box cover over the menu).
  // VR-HUD3: also the cutscene on SCREEN (CUTSCENES row, xr_cutscene_logic.h); the theater suspends the VR HUD inset
  // (xr_theater_logic.h HudInsetSuspended -> gta4_aspect_policy.h g_vr_hud_inset_off): the whole composition on screen.
  // Props (read once a second): debug.gta4.vr_theater_what (bits: 1 pause, 2 loading; default 3), vr_theater_layer
  // (0 / 1: the image layer shown; default 1), pause_flat (0: the pause menu with foveation and the stereo offset), vr_theater_hold (exit hold ms, default 150), vr_theater_dist /
  // vr_theater_width (cm, default 200 / 256).
  quest_theater::Gate theater_gate_;
  quest_theater::Keeper theater_keeper_;
  quest_theater::GuestFlags theater_flags_;
  uint32_t theater_last_screen_ = 0xFFFFFFFFu;  // VR-HUD4: the frontend screen word last logged (0x82BFA124)
  int theater_mode_ = 1;
  int theater_what_ = 3;
  int theater_layer_prop_ = -1;
  bool pause_flat_ = true;  // debug.gta4.pause_flat
  int64_t theater_hold_ms_ = quest_theater::kExitHoldMs;
  float theater_dist_ = quest_theater::kDistance, theater_width_ = quest_theater::kWidth;
  int64_t theater_next_read_ms_ = 0, theater_next_log_ms_ = 0;
  bool theater_fallback_ = false;
  uint64_t theater_serial_ = 0;  // the game frame on the screen: theater_new_ counts its changes
  uint32_t theater_new_ = 0;
  uint32_t theater_frames_ = 0, theater_no_image_ = 0, theater_hud_skips_ = 0, theater_anchor_fail_ = 0;
  XrCompositionLayerQuad theater_quad_{XR_TYPE_COMPOSITION_LAYER_QUAD};

  bool TheaterOn() const { return theater_gate_.on; }

  // Frame, right after xrBeginFrame (before the copy): props, the guest flags, the gate, the anchor.
  void TheaterTick(const XrFrameState& fs) {
    const int64_t now = quest_hud::SteadyMs();
    if (now >= theater_next_read_ms_) {
      theater_next_read_ms_ = now + 1000;
      char text[PROP_VALUE_MAX] = {};
      int mode = menu::Setting("theater", 1) == 0 ? 0 : 1;
      if (__system_property_get("debug.gta4.vr_theater", text) > 0 && text[0]) mode = std::atoi(text) == 0 ? 0 : 1;
      if (mode != theater_mode_) QLOG(ANDROID_LOG_WARN, "XR theater: THEATER %s", mode ? "RDR1" : "OFF");
      theater_mode_ = mode;
      theater_what_ = 3;
      if (__system_property_get("debug.gta4.vr_theater_what", text) > 0 && text[0])
        theater_what_ = std::clamp(std::atoi(text), 0, 3);
      theater_layer_prop_ = -1;
      if (__system_property_get("debug.gta4.vr_theater_layer", text) > 0 && text[0]) theater_layer_prop_ = std::atoi(text);
      pause_flat_ = !(__system_property_get("debug.gta4.pause_flat", text) > 0 && text[0] == '0');
      theater_hold_ms_ = quest_theater::kExitHoldMs;
      if (__system_property_get("debug.gta4.vr_theater_hold", text) > 0 && text[0])
        theater_hold_ms_ = std::clamp(std::atoi(text), 0, 5000);
      theater_dist_ = quest_theater::kDistance;
      if (__system_property_get("debug.gta4.vr_theater_dist", text) > 0 && text[0])
        theater_dist_ = std::clamp(std::atoi(text), 80, 800) / 100.0f;
      theater_width_ = quest_theater::kWidth;
      if (__system_property_get("debug.gta4.vr_theater_width", text) > 0 && text[0])
        theater_width_ = std::clamp(std::atoi(text), 50, 800) / 100.0f;
    }
    uint8_t* const base = quest_theater::g_base.load(std::memory_order_acquire);
    theater_flags_ = quest_theater::ReadFlags(base);
    // VR-HUD3: + the CUTSCENES row on SCREEN while a cutscene plays (xr_cutscene_logic.h, RDR1 Mode::Screen), whatever
    // the PAUSE / LOADING row says.
    const int want = quest_theater::WantedReasonAll(theater_flags_, theater_what_, theater_mode_ != 0,
                                                    quest_cutscene::ScreenWanted());
    const int prev_reason = theater_gate_.reason;
    const int edge = theater_gate_.Step(want, now, theater_hold_ms_);
    quest_theater::g_full_frames.store(theater_gate_.on, std::memory_order_relaxed);
    quest_theater::g_flat_picture.store(theater_gate_.on && theater_gate_.reason == quest_theater::kCutscene,
                                        std::memory_order_relaxed);
    quest_theater::g_pause_frame.store(quest_theater::PauseFrameMode(theater_flags_, want, pause_flat_),
                                       std::memory_order_relaxed);
    if (edge > 0) {
      QLOG(ANDROID_LOG_WARN, "XR theater: ON (%s) pause vis %d tr %u loading %d cutscene %u prep %u",
           quest_theater::ReasonName(want), int(theater_flags_.pause_visible), theater_flags_.transition,
           int(theater_flags_.loading), theater_flags_.cutscene, theater_flags_.cutscene_prep);
    } else if (edge < 0) {
      // VR-HUD3 C: the flags at the exit (a pause page that drops IS_PAUSE_MENU_ACTIVE would show here)
      QLOG(ANDROID_LOG_WARN, "XR theater: OFF (frames %u) pause vis %d tr %u loading %d cutscene %u", theater_frames_,
           int(theater_flags_.pause_visible), theater_flags_.transition, int(theater_flags_.loading),
           theater_flags_.cutscene);
    } else if (theater_gate_.on && want != quest_theater::kNone && want != prev_reason) {
      QLOG(ANDROID_LOG_WARN, "XR theater: reason %s -> %s (pause vis %d tr %u loading %d cutscene %u)",
           quest_theater::ReasonName(prev_reason), quest_theater::ReasonName(want), int(theater_flags_.pause_visible),
           theater_flags_.transition, int(theater_flags_.loading), theater_flags_.cutscene);
    }
    // VR-HUD4: which pause page is up (the frontend's screen word: Map 3 Brief 2 Stats 4 Controls 5 Audio 7 Display 8 Game 0), logged on every change
    // while the pause menu is visible: proves the tab of each capture from this line, not from the pad presses.
    if (theater_flags_.valid && theater_flags_.pause_visible && theater_flags_.screen != theater_last_screen_) {
      QLOG(ANDROID_LOG_WARN, "XR theater: page screen %d -> %u (on %d reason %s)", int(theater_last_screen_),
           theater_flags_.screen, int(theater_gate_.on), quest_theater::ReasonName(theater_gate_.reason));
      theater_last_screen_ = theater_flags_.screen;
    } else if (theater_flags_.valid && !theater_flags_.pause_visible) {
      theater_last_screen_ = 0xFFFFFFFFu;
    }
    if (!theater_gate_.on) return;
    State& s = S();
    const uint64_t epoch = s.space_epoch.load(std::memory_order_relaxed);
    const uint64_t recenters = s.recenter_requests.load(std::memory_order_relaxed);
    if (!theater_keeper_.NeedAnchor(edge > 0, epoch, recenters)) return;
    XrSpaceLocation view{XR_TYPE_SPACE_LOCATION};
    const bool located = XR_SUCCEEDED(X().LocateSpace(view_, local_, fs.predictedDisplayTime, &view));
    const bool ori_ok = located && (view.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
    const bool pos_ok = located && (view.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
    const float q[4] = {view.pose.orientation.x, view.pose.orientation.y, view.pose.orientation.z,
                        view.pose.orientation.w};
    const float p[3] = {pos_ok ? view.pose.position.x : 0.0f, pos_ok ? view.pose.position.y : 0.0f,
                        pos_ok ? view.pose.position.z : 0.0f};
    if (theater_keeper_.Take(q, p, ori_ok, epoch, recenters, theater_dist_)) {
      const quest_theater::Anchor& a = theater_keeper_.anchor;
      theater_fallback_ = false;
      QLOG(ANDROID_LOG_WARN,
           "XR theater: anchored (%s) yaw %.1f pos %.3f %.3f %.3f head %.3f %.3f %.3f pos_ok %d dist %.2f width %.2f "
           "epoch %llu recenters %llu",
           edge > 0 ? "entry" : "recenter / space", a.yaw * 57.29578f, a.pos[0], a.pos[1], a.pos[2], p[0], p[1], p[2],
           int(pos_ok), theater_dist_, theater_width_, (unsigned long long)epoch, (unsigned long long)recenters);
    } else {
      ++theater_anchor_fail_;  // no valid orientation yet: the fallback screen, retried next frame
    }
  }

  // Frame: the theater replaces the projection / quad branch. False = not on (the old branches run).
  bool TheaterLayer(const XrFrameState& fs, bool g3_live, const XrCompositionLayerBaseHeader** layers,
                    uint32_t& count) {
    if (!theater_gate_.on) return false;
    // A 3D image copied only inside the eye windows can still be in the
    // queue on a transition. Never show its unwritten borders as a full quad.
    const bool partial = !g3_live && XW().mode.load(std::memory_order_relaxed) &&
        xrw_shown_src_.valid && XrwQuadMiss(xrw_shown_src_,swapchain_width_,swapchain_height_);
    if (!has_image_ || !fs.shouldRender || partial) {
      ++theater_no_image_;
      return true;  // nothing to show yet: no world layer at all (the void), never the projection
    }
    quest_theater::Anchor a = theater_keeper_.anchor;
    theater_fallback_ = !a.valid;
    if (!a.valid) a = quest_theater::FallbackAnchor(kScreenDistance);
    XrCompositionLayerQuad& q = theater_quad_;
    q = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.layerFlags = 0;  // opaque (RDR1 cinema)
    q.space = local_;
    q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    q.subImage.swapchain = g3_live ? layer_swapchain_ : LayerChain();
    q.subImage.imageRect.extent = {int32_t(swapchain_width_), int32_t(swapchain_height_)};
    q.subImage.imageArrayIndex = quest_theater::PickLayer(theater_layer_prop_);
    q.pose.orientation = {a.q[0], a.q[1], a.q[2], a.q[3]};
    q.pose.position = {a.pos[0], a.pos[1], a.pos[2]};
    quest_theater::QuadSize(swapchain_width_, swapchain_height_, &q.size.width, &q.size.height, theater_width_);
    layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q);
    ++theater_frames_;
    if (shown_serial_ != theater_serial_) {
      theater_serial_ = shown_serial_;
      ++theater_new_;
    }
    if (XW().mode.load(std::memory_order_relaxed)) [[unlikely]] XrwNoteQuad();  // XRW: the whole image shown
    return true;
  }

  // Frame end: one "XR theater" line per 5 s (always: it also proves the flags are read outside the menu).
  void TheaterReport() {
    const int64_t now = quest_hud::SteadyMs();
    if (now < theater_next_log_ms_) return;
    theater_next_log_ms_ = now + 5000;
    const quest_theater::Anchor& a = theater_keeper_.anchor;
    QLOG(ANDROID_LOG_WARN,
         "XR theater mode %d what %d on %d reason %s | frames %u no_image %u hud_skips %u | enters %u exits %u anchors %u "
         "fail %u fallback %d yaw %.1f pos %.3f %.3f %.3f layer %u size %.2f | base %d pause vis %d tr %u loading %d "
         "full_frames %d | cutscene %u screen %d inset_off %d page %u pause_frame %d new_images %u",
         theater_mode_, theater_what_, int(theater_gate_.on), quest_theater::ReasonName(theater_gate_.reason),
         theater_frames_, theater_no_image_, theater_hud_skips_, theater_gate_.enters, theater_gate_.exits,
         theater_keeper_.anchors, theater_anchor_fail_, int(theater_fallback_), a.yaw * 57.29578f, a.pos[0], a.pos[1],
         a.pos[2], quest_theater::PickLayer(theater_layer_prop_), theater_width_,
         int(quest_theater::g_base.load(std::memory_order_relaxed) != nullptr), int(theater_flags_.pause_visible),
         theater_flags_.transition, int(theater_flags_.loading),
         int(quest_theater::g_full_frames.load(std::memory_order_relaxed)), theater_flags_.cutscene,
         int(quest_cutscene::ScreenWanted()), int(quest_theater::HudInsetSuspended()), theater_flags_.screen,
         quest_theater::g_pause_frame.load(std::memory_order_relaxed), theater_new_);
    theater_new_ = 0;
    theater_frames_ = theater_no_image_ = theater_hud_skips_ = theater_anchor_fail_ = 0;
  }

  // Session end.
  void TheaterDestroy() {
    theater_gate_.Reset();
    theater_keeper_.Reset();
    quest_theater::g_full_frames.store(false, std::memory_order_relaxed);
    quest_theater::g_flat_picture.store(false, std::memory_order_relaxed);
    quest_theater::g_pause_frame.store(quest_theater::kPauseNone, std::memory_order_relaxed);
  }
