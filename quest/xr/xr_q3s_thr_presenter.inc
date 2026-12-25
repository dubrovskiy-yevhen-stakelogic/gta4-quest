  // Q3S THR (q3s_thr_logic.h): declare threads to the runtime, XR thread only (debug.gta4.q3s_thr; unset: one time
  // compare per loop iteration, the extension is not enabled and no call is ever made).
  quest_q3s_thr::Applied q3s_thr_applied_[quest_q3s_thr::kSlots];
  std::chrono::steady_clock::time_point q3s_thr_next_{};
  int q3s_thr_after_[quest_q3s_thr::kSlots] = {};  // seconds until the "after" line of a slot (0: none pending)
  // debug.gta4.q3s_sched_xr = "nice[:hexmask]" (the grammar and the plan of q3s_title_logic.h): the XR loop's own nice /
  // affinity. Unset: nothing is changed (the thread keeps what it had: nice -4, all cores).
  quest_q3s_title::Applied q3s_xr_sched_;

  void Q3sXrSchedPoll() {
    namespace q3t = quest_q3s_title;
    char text[PROP_VALUE_MAX] = {};
    const int len = __system_property_get("debug.gta4.q3s_sched_xr", text);
    const q3t::Sched want = q3t::ParseSched(text, len);
    const q3t::Plan plan = q3t::Decide(q3s_xr_sched_, want);
    if (!plan.set_nice && !plan.set_mask) return;
    const pid_t tid = gettid();
    if (plan.need_orig) {
      errno = 0;
      const int nice = getpriority(PRIO_PROCESS, id_t(tid));
      q3s_xr_sched_.orig_nice = (nice == -1 && errno != 0) ? 0 : nice;
      cpu_set_t set;
      CPU_ZERO(&set);
      uint32_t mask = 0;
      if (sched_getaffinity(tid, sizeof(set), &set) == 0)
        for (int cpu = 0; cpu < q3t::kCpus; ++cpu)
          if (CPU_ISSET(cpu, &set)) mask |= 1u << cpu;
      q3s_xr_sched_.orig_mask = mask ? mask : q3t::kCpuMaskAll;
      q3s_xr_sched_.have_orig = true;
    }
    int rc_nice = 0, rc_mask = 0;
    if (plan.set_nice) rc_nice = setpriority(PRIO_PROCESS, id_t(tid), plan.nice);
    if (plan.set_mask) {
      cpu_set_t set;
      CPU_ZERO(&set);
      for (int cpu = 0; cpu < q3t::kCpus; ++cpu)
        if ((plan.mask >> cpu) & 1u) CPU_SET(cpu, &set);
      rc_mask = sched_setaffinity(tid, sizeof(set), &set);
    }
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-sched xr tid %d nice %d%s cpus %x%s%s (had nice %d cpus %x)",
                        int(tid), plan.set_nice ? plan.nice : q3s_xr_sched_.nice, rc_nice ? " FAILED" : "",
                        plan.set_mask ? plan.mask : q3s_xr_sched_.mask, rc_mask ? " FAILED" : "",
                        plan.restored ? " restored" : "", q3s_xr_sched_.orig_nice, q3s_xr_sched_.orig_mask);
    q3t::Commit(&q3s_xr_sched_, want, plan);
  }

  static void Q3sThrState(int tid, char* out, size_t n) {
    errno = 0;
    const int nice = getpriority(PRIO_PROCESS, id_t(tid));
    const int policy = sched_getscheduler(tid);
    sched_param param{};
    sched_getparam(tid, &param);
    cpu_set_t set;
    CPU_ZERO(&set);
    unsigned mask = 0;
    if (sched_getaffinity(tid, sizeof(set), &set) == 0)
      for (int cpu = 0; cpu < 8; ++cpu)
        if (CPU_ISSET(cpu, &set)) mask |= 1u << cpu;
    std::snprintf(out, n, "policy %d rt %d nice %d cpus %x", policy, param.sched_priority, nice, mask);
  }

  // Run loop, every iteration; works once a second.
  void Q3sThrPump() {
    namespace qt = quest_q3s_thr;
    const auto now = std::chrono::steady_clock::now();
    if (now < q3s_thr_next_) return;
    q3s_thr_next_ = now + std::chrono::seconds(1);
    Q3sXrSchedPoll();
    if (!X().SetAndroidApplicationThread) return;  // prop empty at launch or no extension
    if (!running_) return;
    char text[PROP_VALUE_MAX] = {};
    const int len = __system_property_get(qt::kProp, text);
    const qt::Want want = qt::Parse(text, len);
    for (int i = 0; i < qt::kSlots; ++i) {
      const int tid = g_q3s_thr_tid[i].load(std::memory_order_relaxed);
      char state[96];
      if (q3s_thr_after_[i] && --q3s_thr_after_[i] == 0 && tid > 0) {
        Q3sThrState(tid, state, sizeof(state));
        __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-thr %c tid %d after: %s", qt::kLetters[i], tid, state);
      }
      if (!qt::Due(q3s_thr_applied_[i], tid, want.type[i])) continue;
      Q3sThrState(tid, state, sizeof(state));
      const XrResult rc = X().SetAndroidApplicationThread(session_, XrAndroidThreadTypeKHR(want.type[i]), uint32_t(tid));
      qt::Note(&q3s_thr_applied_[i], tid, want.type[i], XR_SUCCEEDED(rc));
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-thr %c tid %d type %d %s rc %d attempt %d before: %s",
                          qt::kLetters[i], tid, int(want.type[i]), qt::TypeName(want.type[i]), int(rc),
                          q3s_thr_applied_[i].attempts, state);
      if (XR_SUCCEEDED(rc)) q3s_thr_after_[i] = 3;
    }
  }
