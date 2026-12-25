// The XR thread's part of the XR_EXT_performance_settings level request, included by quest_xr.cpp inside class
// Presenter (private), after xr_prefetch_presenter.inc. Logic: xr_perf_logic.h (debug.gta4.xr_perf_level; unset for
// the whole process = today's READY calls exactly: CPU 50 then GPU 50, results ignored, no line, PERF_SETTINGS events
// unhandled).
// Hooks (one line each): PollEvents READY -> PerfReady (today's call site); PollEvents -> PerfEvent
// (XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT); Run -> PerfPump (next to RefreshPump; reads the prop once a second while the
// session runs).

  static_assert(int(XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT) == quest_xrperf::kToday, "today's level");
  static_assert(int(XR_PERF_SETTINGS_DOMAIN_CPU_EXT) == quest_xrperf::kDomainCpu &&
                    int(XR_PERF_SETTINGS_DOMAIN_GPU_EXT) == quest_xrperf::kDomainGpu, "domains");
  static_assert(int(XR_PERF_SETTINGS_SUB_DOMAIN_COMPOSITING_EXT) == quest_xrperf::kSubCompositing &&
                    int(XR_PERF_SETTINGS_SUB_DOMAIN_RENDERING_EXT) == quest_xrperf::kSubRendering &&
                    int(XR_PERF_SETTINGS_SUB_DOMAIN_THERMAL_EXT) == quest_xrperf::kSubThermal, "sub-domains");
  static_assert(int(XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT) == quest_xrperf::kNotifNormal &&
                    int(XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT) == quest_xrperf::kNotifWarning &&
                    int(XR_PERF_SETTINGS_NOTIF_LEVEL_IMPAIRED_EXT) == quest_xrperf::kNotifImpaired, "notif levels");

  quest_xrperf::Machine perf_;
  std::chrono::steady_clock::time_point perf_next_{};

  static void PerfReadProp(char (&text)[PROP_VALUE_MAX]) {
    text[0] = 0;
    if (__system_property_get("debug.gta4.xr_perf_level", text) <= 0) text[0] = 0;
  }

  void PerfApply(const quest_xrperf::Plan& pl, const char* text) {
    Xr& x = X();
    XrResult rc = XR_SUCCESS, rg = XR_SUCCESS;
    if (pl.call && x.PerfSettingsSetPerformanceLevel) {
      rc = x.PerfSettingsSetPerformanceLevel(session_, XR_PERF_SETTINGS_DOMAIN_CPU_EXT,
                                             static_cast<XrPerfSettingsLevelEXT>(pl.cpu));
      rg = x.PerfSettingsSetPerformanceLevel(session_, XR_PERF_SETTINGS_DOMAIN_GPU_EXT,
                                             static_cast<XrPerfSettingsLevelEXT>(pl.gpu));
      quest_xrperf::NoteResults(perf_, int(rc), int(rg));
    }
    if (!pl.log) return;  // unset since launch: today, no line
    char line[320];
    quest_xrperf::FormatPlan(line, sizeof(line), pl, text, int(rc), int(rg), x.PerfSettingsSetPerformanceLevel != nullptr,
                             perf_.events);
    QLOG(ANDROID_LOG_WARN, "XR perf level: %s", line);
  }

  // PollEvents, XR_SESSION_STATE_READY after a successful xrBeginSession (today's call site and condition).
  void PerfReady() {
    char text[PROP_VALUE_MAX];
    PerfReadProp(text);
    quest_xrperf::Plan pl = quest_xrperf::AtReady(perf_, text);
    if (!X().PerfSettingsSetPerformanceLevel) {
      pl.call = false;  // today: no call without the extension
      if (pl.log) PerfApply(pl, text);
      return;
    }
    PerfApply(pl, text);
    perf_next_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  }

  // Run loop, every iteration; works once a second while the session runs.
  void PerfPump() {
    if (!running_ || !X().PerfSettingsSetPerformanceLevel) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < perf_next_) return;
    perf_next_ = now + std::chrono::seconds(1);
    char text[PROP_VALUE_MAX];
    PerfReadProp(text);
    const quest_xrperf::Plan pl = quest_xrperf::Hot(perf_, text);
    if (pl.call || pl.log) PerfApply(pl, text);
  }

  // PollEvents: XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT (ignored as today while the prop was never set).
  void PerfEvent(const XrEventDataPerfSettingsEXT& ev) {
    if (!quest_xrperf::NoteEvent(perf_)) return;
    char line[200];
    quest_xrperf::FormatEvent(line, sizeof(line), perf_, int(ev.domain), int(ev.subDomain), int(ev.fromLevel),
                              int(ev.toLevel));
    QLOG(ANDROID_LOG_WARN, "XR perf event: %s", line);
  }
