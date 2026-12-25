// GPU timestamps of
//  * XR-1: the presenter's guest -> ring blit (both eyes in one command buffer: the "pair" of blits;
//    vulkan_presenter.cpp QuestGuestCopy submits [begin, copy, end, check?] in one vkQueueSubmit on the SDK
//    graphics queue 0), one query pair per ring slot, read after the slot's fence (UpdateFinishedWrites);
//  * XR-2: the XR thread's ring -> swapchain copy (Presenter::CopyToSwapchain, the XR queue, parallel to the
//    frame: it measures contention, not a share of busy), two pairs used in turn, read after fence_.
// Measurement only, cvar gta4_quest_xr_ts (hot). Off: no query pool, no extra command buffer, the submits exactly
// as before; the cost off is one cvar read per guest copy (presenter thread) and one relaxed atomic load per XR
// copy (XR thread). Both timestamps are BOTTOM_OF_PIPE: the begin is written once the queue's earlier work is done,
// so end - begin is the duration of the copy on its queue (preemption by the other queue included).
// The buffers are recorded ONCE per pair (flags 0, resubmitted; never pending when resubmitted: XR-1 pair i goes
// only with slot i's fence, a slot is chosen only after it signalled; XR-2 waits fence_ before each submit) - a
// record per copy cost 7-8 ms CPU on Adreno (K5-a). Statistics: quest/xr/xr_ts_logic.h, appended to the 5 s
// "XR present" line (logcat GTA4XR) once the cvar was ever on.
// Included by quest_xr.cpp inside namespace quest_xr { namespace { (after State / ImageBarrier, before
// UpdateFinishedWrites).

constexpr double kXrTsMaxNs = 1e9;  // a pair longer than 1 s is bogus (xr_ts_logic.h kXrTsPairBad)

struct XrTsDevice {
  std::mutex mutex;  // the one-time init (either thread)
  std::atomic<int> state{0};  // 0 not tried, 1 ready, -1 unavailable (logged once)
  PFN_vkCreateQueryPool CreateQueryPool = nullptr;
  PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
  PFN_vkCmdResetQueryPool CmdResetQueryPool = nullptr;
  PFN_vkCmdWriteTimestamp CmdWriteTimestamp = nullptr;
  PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
  uint32_t valid_bits = 0;
  double period_ns = 0.0;
};
XrTsDevice& XrTsDev() {
  static XrTsDevice device;
  return device;
}
// Presenter thread writes (each guest copy reads the cvar), XR thread reads (XR-2 arm, report).
std::atomic<bool> g_xr_ts_on{false};
// xr_dl_presenter.inc DlSetup; false with debug.gta4.xr_latch_submit unset: the XR-1 / XR-2 GPU timestamps on while a
// D1 session runs (gpu_late needs the XR-2 GPU end, the allowance the XR-1 one).
std::atomic<bool> g_dl_ts{false};

bool XrTsEnsureDevice() {
  XrTsDevice& t = XrTsDev();
  const int known = t.state.load(std::memory_order_acquire);
  if (known) return known > 0;
  std::lock_guard<std::mutex> lock(t.mutex);
  if (t.state.load(std::memory_order_relaxed)) return t.state.load(std::memory_order_relaxed) > 0;
  State& s = S();
  const auto device_fn = [&](const char* name) { return s.vk.gdpa(s.device, name); };
  t.CreateQueryPool = reinterpret_cast<PFN_vkCreateQueryPool>(device_fn("vkCreateQueryPool"));
  t.DestroyQueryPool = reinterpret_cast<PFN_vkDestroyQueryPool>(device_fn("vkDestroyQueryPool"));
  t.CmdResetQueryPool = reinterpret_cast<PFN_vkCmdResetQueryPool>(device_fn("vkCmdResetQueryPool"));
  t.CmdWriteTimestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp>(device_fn("vkCmdWriteTimestamp"));
  t.GetQueryPoolResults =
      reinterpret_cast<PFN_vkGetQueryPoolResults>(device_fn("vkGetQueryPoolResults"));
  const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
      s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceProperties"));
  const auto queue_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
      s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
  bool ok = t.CreateQueryPool && t.DestroyQueryPool && t.CmdResetQueryPool && t.CmdWriteTimestamp &&
            t.GetQueryPoolResults && properties && queue_properties;
  if (ok) {
    VkPhysicalDeviceProperties device_properties{};
    properties(s.physical, &device_properties);
    t.period_ns = double(device_properties.limits.timestampPeriod);
    uint32_t family_count = 0;
    queue_properties(s.physical, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    queue_properties(s.physical, &family_count, families.data());
    // XR-1 (SDK graphics queue 0) and XR-2 (the XR queue) are both queues of s.family.
    t.valid_bits = s.family < family_count ? families[s.family].timestampValidBits : 0;
    ok = t.valid_bits > 0 && t.period_ns > 0.0;
  }
  QLOG(ok ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR,
       "xr-ts: %s (family %u, timestampValidBits %u, timestampPeriod %.3f ns)",
       ok ? "ready" : "UNAVAILABLE, XR timestamps off", s.family, t.valid_bits, t.period_ns);
  t.state.store(ok ? 1 : -1, std::memory_order_release);
  return ok;
}

// One query pool of 2 * count timestamps and two pre-recorded buffers per pair: begin = [reset the pair,
// timestamp 2i], end = [timestamp 2i + 1]. Owned by one thread (XR-1: presenter, ring_mutex held; XR-2: XR thread).
struct XrTsPairs {
  VkQueryPool pool = VK_NULL_HANDLE;
  VkCommandPool commands = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> begin, end;
  std::vector<uint8_t> pending;  // pair i submitted, not read yet
  bool failed = false;
  double record_ms = 0.0;  // the one-time record (logged)
  XrTsWindow window;
  // xr_dtrace*.inc: the raw ticks of the last Collect, read right after it by the trace.
  int last_index = -1;
  bool last_ok = false;
  uint64_t last_begin = 0, last_end = 0;

  bool Ensure(uint32_t count, const char* name) {
    if (pool) return true;
    if (failed || !XrTsEnsureDevice()) return false;
    failed = true;  // until fully built
    State& s = S();
    Device& d = s.vk;
    XrTsDevice& t = XrTsDev();
    const auto start = std::chrono::steady_clock::now();
    VkQueryPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pool_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    pool_info.queryCount = 2 * count;
    VkCommandPoolCreateInfo command_pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    command_pool_info.queueFamilyIndex = s.family;
    std::vector<VkCommandBuffer> buffers(2 * count, VK_NULL_HANDLE);
    bool ok = t.CreateQueryPool(s.device, &pool_info, nullptr, &pool) == VK_SUCCESS &&
              d.CreateCommandPool(s.device, &command_pool_info, nullptr, &commands) == VK_SUCCESS;
    if (ok) {
      VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      allocate.commandPool = commands;
      allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      allocate.commandBufferCount = 2 * count;
      ok = d.AllocateCommandBuffers(s.device, &allocate, buffers.data()) == VK_SUCCESS;
    }
    for (uint32_t i = 0; ok && i < count; ++i) {
      VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};  // flags 0
      const VkCommandBuffer b = buffers[2 * i], e = buffers[2 * i + 1];
      ok = d.BeginCommandBuffer(b, &begin_info) == VK_SUCCESS;
      if (!ok) break;
      t.CmdResetQueryPool(b, pool, 2 * i, 2);
      t.CmdWriteTimestamp(b, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, 2 * i);
      ok = d.EndCommandBuffer(b) == VK_SUCCESS && d.BeginCommandBuffer(e, &begin_info) == VK_SUCCESS;
      if (!ok) break;
      t.CmdWriteTimestamp(e, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, 2 * i + 1);
      ok = d.EndCommandBuffer(e) == VK_SUCCESS;
    }
    record_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!ok) {
      QLOG(ANDROID_LOG_ERROR, "xr-ts: %s query pool / buffers failed; %s timestamps off", name, name);
      Destroy();  // (nothing of it was submitted)
      failed = true;
      return false;
    }
    begin.resize(count);
    end.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
      begin[i] = buffers[2 * i];
      end[i] = buffers[2 * i + 1];
    }
    pending.assign(count, 0);
    failed = false;
    QLOG(ANDROID_LOG_INFO, "xr-ts: %s %u query pairs, buffers recorded in %.2f ms", name, count, record_ms);
    return true;
  }

  // Pair i's fence signalled: read it (no WAIT; an unavailable pair counts as na). Returns the duration in ns, -1 when
  // nothing was read or the pair is na / bad (A3 XR2D: a draw's pair feeds its trip).
  double Collect(uint32_t i) {
    if (i >= pending.size() || !pending[i]) return -1.0;
    pending[i] = 0;
    XrTsDevice& t = XrTsDev();
    uint64_t raw[4] = {};
    t.GetQueryPoolResults(S().device, pool, 2 * i, 2, sizeof(raw), raw, 2 * sizeof(uint64_t),
                          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    double ns = 0.0;
    const XrTsPairStatus status = XrTsDecodePair(raw, t.valid_bits, t.period_ns, kXrTsMaxNs, &ns);
    window.Note(status, ns);
    last_index = int(i);
    last_ok = status == kXrTsPairOk;
    last_begin = raw[0];
    last_end = raw[2];
    return status == kXrTsPairOk ? ns : -1.0;
  }

  // The device is idle (DeviceWaitIdle) or nothing of it was submitted.
  void Destroy() {
    State& s = S();
    if (commands) s.vk.DestroyCommandPool(s.device, commands, nullptr);
    if (pool) XrTsDev().DestroyQueryPool(s.device, pool, nullptr);
    commands = VK_NULL_HANDLE;
    pool = VK_NULL_HANDLE;
    begin.clear();
    end.clear();
    pending.clear();
  }

  // The owner (XR-2: the presenter / XR session; XR-1: the VkDevice) goes away: free everything and forget a
  // failure and the statistics of it, so a re-created presenter / device starts clean.
  void Reset() {
    Destroy();
    failed = false;
    record_ms = 0.0;
    window.Reset();
  }
};

// BeforeDestroyDevice (XR thread joined, ring_mutex held, after XrTs1 / XrTs2 were destroyed): the PFNs and
// timestampValidBits / timestampPeriod belong to the old VkDevice; an in-process re-created device must
// query them again (otherwise Ensure would call stale device-level PFNs on it). The "XR present" tail goes
// back to "" until the cvar is on again.
void XrTsResetDevice() {
  XrTsDevice& t = XrTsDev();
  std::lock_guard<std::mutex> lock(t.mutex);
  t.CreateQueryPool = nullptr;
  t.DestroyQueryPool = nullptr;
  t.CmdResetQueryPool = nullptr;
  t.CmdWriteTimestamp = nullptr;
  t.GetQueryPoolResults = nullptr;
  t.valid_bits = 0;
  t.period_ns = 0.0;
  t.state.store(0, std::memory_order_release);
}

// XR-1: ring_mutex held (presenter: arm / submit; either thread: Collect in UpdateFinishedWrites, report).
XrTsPairs& XrTs1() {
  static XrTsPairs pairs;
  return pairs;
}
// The buffers armed for the copy BeginGuestCopy just prepared (presenter thread only).
struct XrTsArmed {
  int slot = -1;
  bool handed = false;  // GuestCopyTimestamps gave them to the caller (it submits them with the copy)
};
XrTsArmed& XrTs1Armed() {
  static XrTsArmed armed;
  return armed;
}
// XR-2: XR thread only.
XrTsPairs& XrTs2() {
  static XrTsPairs pairs;
  return pairs;
}
int g_xr_ts2_next = 0;     // XR thread: the pair of the next XR-2 submit (two used in turn)
int g_xr_ts2_pending = -1;  // XR thread: the pair submitted with fence_ (-1 none)

// BeginGuestCopy, ring_mutex held, a copy into ring slot `slot` is about to be returned. The one cvar read.
void XrTsArmGuest(int slot) {
  XrTsArmed& armed = XrTs1Armed();
  armed = XrTsArmed{};
  // (D0: debug.gta4.xr_dtrace 1 needs the XR-1 / XR-2 GPU intervals: the timestamps on with it)
  const bool on = REXCVAR_GET(gta4_quest_xr_ts) != 0 || DtOn() || g_dl_ts.load(std::memory_order_relaxed);
  g_xr_ts_on.store(on, std::memory_order_relaxed);
  if (!on || slot < 0 || slot >= kSlots || !XrTs1().Ensure(kSlots, "xr1")) return;
  armed.slot = slot;
}

// EndGuestCopy, ring_mutex held.
void XrTsGuestEnded(int slot, bool submitted) {
  XrTsArmed& armed = XrTs1Armed();
  if (armed.slot < 0) return;
  if (armed.slot == slot && armed.handed && submitted) XrTs1().pending[slot] = 1;
  armed = XrTsArmed{};
}

// UpdateFinishedWrites, ring_mutex held: slot `slot`'s fence signalled.
inline void XrTsGuestFinished(int slot) {
  XrTsPairs& pairs = XrTs1();
  if (!pairs.pending.empty()) pairs.Collect(uint32_t(slot));
}

// "submit XR-1 -> its fence seen signalled by the CPU" per guest copy (the latency a G3 target is held for), only
// while gta4_quest_xr_ts is on. ring_mutex held (EndGuestCopy stamps, UpdateFinishedWrites notes); reported as
// the xr1_lat tail of the "XR present" line.
XrTsWindow& XrTs1Lat() {
  static XrTsWindow window;
  return window;
}
uint64_t XrTsNowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
// EndGuestCopy of a submitted copy: the stamp (0 = not timed).
uint64_t XrTsXr1Stamp() { return g_xr_ts_on.load(std::memory_order_relaxed) ? XrTsNowNs() : 0; }
// UpdateFinishedWrites, kWriting -> kReady.
inline void XrTsXr1Latency(uint64_t submit_ns) {
  if (!submit_ns) return;
  const uint64_t now = XrTsNowNs();
  if (now > submit_ns) XrTs1Lat().Add(double(now - submit_ns) * 1e-3);
}

// XR thread, CopyToSwapchain right after the fence_ wait: the previous XR-2 pair finished. XR2D: the pair read and
// its duration (ns; -1 none / na / bad) for the draw trip.
void XrTsXr2Finished(int* pair_out = nullptr, double* ns_out = nullptr) {
  if (g_xr_ts2_pending < 0) return;
  const double ns = XrTs2().Collect(uint32_t(g_xr_ts2_pending));
  if (pair_out) *pair_out = g_xr_ts2_pending;
  if (ns_out) *ns_out = ns;
  g_xr_ts2_pending = -1;
}

// XR thread, before the XR-2 submit (fence_ signalled, nothing of XR-2 pending): the pair to wrap the copy in
// (-1 = none: off, unavailable, or a capture / check submit whose readbacks would be timed too).
// Called BEFORE CopyToSwapchain's record_start, so the one-time Ensure (pool + recording the buffers) is not
// added to the K5-a record_ms_ of that window.
// xr_inflight_presenter.inc, the XR-2 latch: record >= 0 = pair `record` of `records` (one pair per in-flight record,
// read at that record's reap); -1 = the two pairs used in turn (today).
// XR2D: `force` = this XR-2 submit draws: the pair is armed whatever gta4_quest_xr_ts.
int XrTsXr2Arm(bool plain_copy, VkCommandBuffer* begin, VkCommandBuffer* end, int record = -1, int records = 2,
               bool force = false) {
  if ((!g_xr_ts_on.load(std::memory_order_relaxed) && !force) || !plain_copy) return -1;
  XrTsPairs& pairs = XrTs2();
  if (!pairs.Ensure(uint32_t(std::max(records, 2)), "xr2")) return -1;
  if (record >= int(pairs.begin.size())) return -1;
  const int pair = record >= 0 ? record : g_xr_ts2_next;
  if (record < 0) g_xr_ts2_next ^= 1;
  *begin = pairs.begin[pair];
  *end = pairs.end[pair];
  return pair;
}

// XR thread, after the XR-2 submit.
void XrTsXr2Submitted(int pair, bool submitted) {
  if (pair < 0) return;
  if (submitted) {
    XrTs2().pending[pair] = 1;
    g_xr_ts2_pending = pair;
  }
}

// XR thread, the 5 s "XR present" line: "" until the cvar was first on, then
// "; xr_ts on|off xr1 n= mean_us= p90_us= max_us= na= bad=; xr2 n= ..." (windows reset).
std::string XrTsReport() {
  if (XrTsDev().state.load(std::memory_order_acquire) == 0) return std::string();
  State& s = S();
  char xr1[160] = {}, xr2[160] = {}, lat[160] = {};
  {
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    XrTsPairs& pairs = XrTs1();
    if (pairs.failed) {
      std::snprintf(xr1, sizeof(xr1), "xr1 FAILED");
    } else {
      XrTsFormat(xr1, sizeof(xr1), "xr1", pairs.window);
    }
    pairs.window.Reset();
    XrTsFormatLatency(lat, sizeof(lat), "; xr1_lat", XrTs1Lat());
    XrTs1Lat().Reset();
  }
  XrTsPairs& pairs2 = XrTs2();
  if (pairs2.failed) {
    std::snprintf(xr2, sizeof(xr2), "xr2 FAILED");
  } else {
    XrTsFormat(xr2, sizeof(xr2), "xr2", pairs2.window);
  }
  pairs2.window.Reset();
  const bool on = g_xr_ts_on.load(std::memory_order_relaxed);
  const bool unavailable = XrTsDev().state.load(std::memory_order_acquire) < 0;
  return std::string("; xr_ts ") + (unavailable ? "UNAVAILABLE" : (on ? "on" : "off")) + " " + xr1 + "; " +
         xr2 + lat;
}
