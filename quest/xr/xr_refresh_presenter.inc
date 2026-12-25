// Request the 72 Hz display refresh (port of RDR1 native/src/runtime/DisplayRefresh.h). Included inside
// class Presenter (quest_xr.cpp, after xr_pace_presenter.inc).
//
// Why: the app never asked for a rate, so it ran at the Horizon system default. That was 72 Hz; after a reboot of the
// headset (Horizon OS 2.10.0) VrApi showed "FPS=45/90": the display ran at 90 Hz, AppSW halved it to 45 Hz and the 36 +
// AppSW plan (72 Hz) was gone. Fix: like RDR1, ask for 72 Hz in the running session, check it with
// xrGetDisplayRefreshRateFB once a second, at most 3 requests (no loop against a runtime policy), and follow
// XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB (the pacer's base period follows the real rate).
//   debug.gta4.xr_refresh   unset = 72; "0" = no request (the system default, the old behaviour); 60..120 = that rate
// Log: "XR refresh: ..." (GTA4XR) at every request / change; the 5 s "XR present" line is unchanged.

  PFN_xrEnumerateDisplayRefreshRatesFB rr_enumerate_ = nullptr;
  PFN_xrGetDisplayRefreshRateFB rr_get_ = nullptr;
  PFN_xrRequestDisplayRefreshRateFB rr_request_ = nullptr;
  float rr_target_ = 0.0f;   // 0 = off
  float rr_actual_ = 0.0f;
  unsigned rr_attempts_ = 0;
  std::chrono::steady_clock::time_point rr_next_{};
  bool rr_on_ = false;
  bool rr_logged_excluded_ = false;
  std::chrono::steady_clock::time_point rr_last_request_{}, rr_last_regrant_{};

  static float RefreshTargetFromProp() {
    char v[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.xr_refresh", v);
    if (!v[0]) return 72.0f;
    const float f = std::strtof(v, nullptr);
    if (!(f >= 60.0f && f <= 120.0f)) return 0.0f;  // "0" / junk: no request
    return f;
  }

  // CreateSession, right after xrCreateSession (the FB calls take the session; the request itself is made in the pump
  // once the session runs, like RDR1: "Enumerate in the running session, not once before xrBeginSession").
  void RefreshSetup() {
    rr_target_ = RefreshTargetFromProp();
    if (!S().refresh_rate) {
      QLOG(ANDROID_LOG_WARN, "XR refresh: XR_FB_display_refresh_rate not enabled, the system rate stays");
      return;
    }
    if (rr_target_ <= 0.0f) {
      QLOG(ANDROID_LOG_WARN, "XR refresh: debug.gta4.xr_refresh 0, no request (system default)");
      return;
    }
    rr_on_ = XrLoad("xrEnumerateDisplayRefreshRatesFB", rr_enumerate_) && XrLoad("xrGetDisplayRefreshRateFB", rr_get_) &&
             XrLoad("xrRequestDisplayRefreshRateFB", rr_request_);
    rr_attempts_ = 0;
    rr_next_ = {};
  }

  // Run loop, every iteration while the session runs; works once a second.
  void RefreshPump() {
    if (!rr_on_ || !running_) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < rr_next_) return;
    rr_next_ = now + std::chrono::seconds(1);
    float rate = 0.0f;
    const XrResult g = rr_get_(session_, &rate);
    const float before = rr_actual_;
    rr_actual_ = XR_SUCCEEDED(g) && std::isfinite(rate) && rate > 0.0f ? rate : 0.0f;
    if (rr_actual_ > 0.0f && rr_actual_ != before) RefreshApply(rr_actual_, "get");
    if (rr_actual_ == rr_target_) return;
    // run 2: Horizon 2.10 switched a running session 72 -> 90 Hz again ~309 s after the launch (the moment the docks
    // lamps go off), after the 3-request burst was spent. Past the burst: one slow retry every 60 s (a request a minute
    // is no loop against a runtime policy); a drift away from the target grants a new burst (RefreshChanged).
    if (rr_attempts_ >= 3 && now - rr_last_request_ < std::chrono::seconds(60)) return;
    float rates[32] = {};
    uint32_t count = 0;
    bool list_valid = false, offered = false;
    XrResult e = rr_enumerate_(session_, 0, &count, nullptr);
    if (XR_SUCCEEDED(e) && count > 0 && count <= 32) {
      e = rr_enumerate_(session_, 32, &count, rates);
      list_valid = XR_SUCCEEDED(e) && count > 0 && count <= 32;
      for (uint32_t i = 0; list_valid && i < count; ++i) {
        if (!std::isfinite(rates[i]) || rates[i] <= 0.0f) list_valid = false;
        else if (rates[i] == rr_target_) offered = true;
      }
    }
    char list[160] = {};
    size_t at = 0;
    for (uint32_t i = 0; list_valid && i < count && at + 8 < sizeof(list); ++i)
      at += size_t(std::snprintf(list + at, sizeof(list) - at, "%s%.0f", i ? " " : "", rates[i]));
    if (list_valid && !offered) {  // RDR1: an explicit exclusion by a valid list is respected (no attempt spent)
      if (rr_logged_excluded_) return;
      rr_logged_excluded_ = true;
      QLOG(ANDROID_LOG_WARN, "XR refresh: %.0f Hz not offered (rates %s, current %.1f), no request", rr_target_, list,
           rr_actual_);
      return;
    }
    ++rr_attempts_;
    rr_last_request_ = now;
    const XrResult r = rr_request_(session_, rr_target_);
    QLOG(ANDROID_LOG_WARN, "XR refresh: request %.0f Hz (attempt %u/3, current %.1f, rates %s) -> %d", rr_target_,
         rr_attempts_, rr_actual_, list_valid ? list : "?", int(r));
  }

  // PollEvents: XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB.
  void RefreshChanged(const XrEventDataDisplayRefreshRateChangedFB& ev) {
    QLOG(ANDROID_LOG_WARN, "XR refresh: changed %.1f -> %.1f Hz (target %.0f)", ev.fromDisplayRefreshRate,
         ev.toDisplayRefreshRate, rr_target_);
    if (std::isfinite(ev.toDisplayRefreshRate) && ev.toDisplayRefreshRate > 0.0f) {
      rr_actual_ = ev.toDisplayRefreshRate;
      RefreshApply(rr_actual_, "event");
    }
    rr_next_ = {};  // confirm with get on the next pump
    // Drift away from a reached target (system policy, at ~309 s): a new 3-request burst, at most every 30 s.
    const auto now = std::chrono::steady_clock::now();
    if (rr_on_ && ev.fromDisplayRefreshRate == rr_target_ && ev.toDisplayRefreshRate != rr_target_ &&
        now - rr_last_regrant_ >= std::chrono::seconds(30)) {
      rr_last_regrant_ = now;
      rr_attempts_ = 0;
      QLOG(ANDROID_LOG_WARN, "XR refresh: drifted off %.0f Hz, new request burst", rr_target_);
    }
  }

  // The pacer's base / pair period follow the real rate (it read the rate once at session creation).
  void RefreshApply(float hz, const char* why) {
    if (pace_on_ && std::fabs(double(hz) - pace_refresh_hz_) > 0.5) {
      pace_refresh_hz_ = double(hz);
      pace_base_ns_ = PaceBasePeriodNs(pace_refresh_hz_, 0);
      pace_pair_ns_ = 2 * pace_base_ns_;
      pace_min_pdp_ = 0;
      // live, the gate keeps the old pair (t_pair_ns: WaitNs, stale test), A and the grid
      // parity: drop live like a session change (PaceSession); it re-settles 250 ms and goes live on the new pair.
      const bool was_live = pace_live_;
      if (pace_live_) {
        pace_why_ = kPaceWhySession;
        PaceGoLive(false, M29MonoNs());
      }
      pace_session_since_ = 0;
      PaceApplyDeferred();
      QLOG(ANDROID_LOG_WARN, "XR refresh: pacer base %.3f pair %.3f ms (%s %.1f Hz)%s", pace_base_ns_ * 1e-6,
           pace_pair_ns_ * 1e-6, why, hz, was_live ? ", live dropped to re-settle" : "");
    }
  }

  // PollEvents, XR_SESSION_STATE_READY after a successful xrBeginSession (as RDR1 DisplayRefresh::begin): a new
  // 3-request budget per begin (doff / sleep -> wake may bring the system rate back).
  void RefreshBegin() {
    rr_attempts_ = 0;
    rr_next_ = {};
    rr_actual_ = 0.0f;
  }
