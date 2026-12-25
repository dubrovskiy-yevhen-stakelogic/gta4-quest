// The device / paint-thread side of the in-flight latch, included by quest_xr.cpp (namespace quest_xr, anonymous) after
// xr_dtrace_dev.inc, before UpdateFinishedWrites.
// Logic: xr_dl_logic.h; the XR thread's part: xr_dl_presenter.inc.
//
// With debug.gta4.xr_latch_submit unset nothing here runs but one relaxed / plain load per hook: DlD().launched is set
// only by a session that latched the prop (xr_dl_presenter.inc DlSetup), the XR-1 signal only while DlD().arm.
//  * xr1_tl: ONE timeline semaphore per VkDevice, created by the XR thread at the first launched session (ring_mutex),
//    destroyed in BeforeDestroyDevice after DeviceWaitIdle (DlDeviceDestroyed). Its values are ring serials
//    (s.next_serial never goes back for the device's life). XR-1 of a copy handed out while armed signals xr1_tl =
//    slot.serial through ImageAccessSubmit::Attach's extra signal (vulkan_presenter.cpp QuestGuestCopy:
//    GuestCopy::xr1_tl / xr1_value). It is NEVER host-signalled [7g].
//  * [7e] Xr1Order (ring_mutex): one signalled copy at a time (Begin in BeginGuestCopy, End in EndGuestCopy), one
//    VkQueue (GuestCopy::queue, set by the caller after its submit), serials increasing. A violation disarms at once (no
//    further value is ever submitted), latches DlD().order_bad and logs one "XR dl order refused" line. Lifetime:
//order_bad, like xr1_tl and the serial order, lives as long as the VkDevice (reset only by
//    DlDeviceDestroyed): the XR thread turns D1 off for this session AND for every later XR session on the same device
//    (its first DlFrameGate sees order_bad). A session restart never re-arms a device that broke the order. Residual: the copy that revealed a second queue already went out with its value;
//    it is never waited for (not eligible: its slot loses dl_signal), and nothing after it signals.
//  * Every submitted ring copy of a launched session stamps its XR-1 submit (the stall rule, the margin) and resolves a
//    pending nothing-newer latch (RDR1's 12 ms miss rule).
// Locks: ring_mutex for everything but the atomics (XR thread reads them without it).

struct DlDev {
  std::atomic<bool> timeline_feature{false};  // CreateVulkanDevice: timelineSemaphore enabled in the device's chain
  // ring_mutex:
  bool launched = false;  // a session latched debug.gta4.xr_latch_submit (stamps + order bookkeeping on)
  bool arm = false;       // XR-1 copies carry the xr1_tl signal now
  VkSemaphore tl = VK_NULL_HANDLE;
  bool fns_loaded = false;
  PFN_vkCreateSemaphore CreateSemaphore = nullptr;
  PFN_vkDestroySemaphore DestroySemaphore = nullptr;
  PFN_vkGetSemaphoreCounterValue GetCounter = nullptr;
  quest_dl::Xr1Order order;
  int order_why = 0;
  bool order_logged = false;
  // any thread:
  std::atomic<bool> order_bad{false};
  std::atomic<int64_t> last_xr1_ns{0};   // CLOCK_MONOTONIC (M29MonoNs) of the last submitted ring copy
  std::atomic<int64_t> nothing_due{0};   // the XR thread's nothing-newer latch time (0: none)
  std::atomic<uint32_t> miss{0}, miss_dropped{0};  // cumulative (the XR thread reports increments)
  std::atomic<uint64_t> queue{0};        // the XR-1 queue (Xr1Order's), for the line
};
DlDev& DlD() {
  static DlDev d;
  return d;
}
// (g_dl_ts, the XR-1 / XR-2 timestamps on while a D1 session runs: xr_ts.inc)

// CreateVulkanDevice: is timelineSemaphore enabled in the final request's chain (Vulkan12Features or the KHR struct)?
// A pointer walk, no Vulkan call.
void DlNoteDevice(const void* chain) {
  bool on = false;
  for (auto* n = static_cast<const VkBaseInStructure*>(chain); n; n = n->pNext) {
    if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
      on = on || reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(n)->timelineSemaphore == VK_TRUE;
    if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES)
      on = on || reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures*>(n)->timelineSemaphore == VK_TRUE;
  }
  DlD().timeline_feature.store(on, std::memory_order_release);
}

// (z27 device fix) the SDK enables timelineSemaphore only with its separate native offscreen queue (vulkan_device.cpp:
// has_native_offscreen_queue), which is off on Quest 3, so every D1 launch was refused with kDlRefTimeline ("no
// timelineSemaphore feature on the device") and the arm ran the kReady path. With debug.gta4.xr_latch_submit set at
// device creation (any value: a launch at 0 may go to 1 hot) and the device supporting it, set timelineSemaphore in the
// request: in the SDK's Vulkan12Features / TimelineSemaphoreFeatures when chained (both in one chain is
// VUID-VkDeviceCreateInfo-pNext-02830), else chain `own` (lives until the create). Prop unset: no query, no write (HEAD
// exactly). The SDK's properties_.timelineSemaphore stays as it was (nothing of the SDK changes path).
void DlEnableTimeline(VkInstance instance, VkPhysicalDevice physical, VkDeviceCreateInfo& augmented,
                      VkPhysicalDeviceTimelineSemaphoreFeatures* own) {
  char text[PROP_VALUE_MAX] = {};
  // (D2: a latched debug.gta4.xr_hgate needs it too; HgReadLaunch ran right before this) (C6: SPACEWARP
  // ON RDR1 with the prop empty = "1", SwProp)
  const bool dl = SwProp("debug.gta4.xr_latch_submit", quest_sw::kLatchSubmit, text) > 0;
  if (!dl && !HgOn()) return;
  auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
      S().vk_gipa(instance, "vkGetPhysicalDeviceFeatures2"));
  VkPhysicalDeviceTimelineSemaphoreFeatures q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
  VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  f2.pNext = &q;
  if (features2) features2(physical, &f2);
  const char* how = "unsupported";
  if (q.timelineSemaphore) {
    how = nullptr;
    for (auto* n = static_cast<VkBaseOutStructure*>(const_cast<void*>(augmented.pNext)); n; n = n->pNext) {
      if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
        reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(n)->timelineSemaphore = VK_TRUE;
        how = "Vulkan12Features";
        break;
      }
      if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) {
        reinterpret_cast<VkPhysicalDeviceTimelineSemaphoreFeatures*>(n)->timelineSemaphore = VK_TRUE;
        how = "TimelineSemaphoreFeatures";
        break;
      }
    }
    if (!how) {
      *own = VkPhysicalDeviceTimelineSemaphoreFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
      own->timelineSemaphore = VK_TRUE;
      own->pNext = const_cast<void*>(augmented.pNext);
      augmented.pNext = own;
      how = "chained";
    }
  }
  if (dl) {
    QLOG(ANDROID_LOG_WARN, "XR latch-submit device: timelineSemaphore supported %d, enabled via %s (prop '%s')",
         int(q.timelineSemaphore), how, text);
  } else {
    QLOG(ANDROID_LOG_WARN, "XR hgate device: timelineSemaphore supported %d, enabled via %s", int(q.timelineSemaphore),
         how);
  }
}

// ring_mutex held: the device-level functions (once per device). false: missing.
bool DlLoadFnsLocked() {
  DlDev& d = DlD();
  State& s = S();
  if (!d.fns_loaded && s.device && s.vk.gdpa) {
    d.fns_loaded = true;
    d.CreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(s.vk.gdpa(s.device, "vkCreateSemaphore"));
    d.DestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(s.vk.gdpa(s.device, "vkDestroySemaphore"));
    PFN_vkVoidFunction f = s.vk.gdpa(s.device, "vkGetSemaphoreCounterValue");
    if (!f) f = s.vk.gdpa(s.device, "vkGetSemaphoreCounterValueKHR");
    d.GetCounter = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(f);
  }
  return d.CreateSemaphore && d.DestroySemaphore && d.GetCounter;
}
// ring_mutex held: xr1_tl (kept for the device's life). false: the create failed.
bool DlEnsureTimelineLocked() {
  DlDev& d = DlD();
  if (d.tl) return true;
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  type.initialValue = 0;  // (the values are ring serials, >= 1 and increasing for the device's life)
  VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  info.pNext = &type;
  VkSemaphore sem = VK_NULL_HANDLE;
  if (d.CreateSemaphore(S().device, &info, nullptr, &sem) != VK_SUCCESS || !sem) return false;
  d.tl = sem;
  return true;
}

// ring_mutex held: [7e] violated -> no more signals for the device's life, D1 off for this and every later session on
// it (the XR thread reads order_bad), one line.
void DlOrderBadLocked(int why) {
  DlDev& d = DlD();
  d.arm = false;
  if (!d.order_why) d.order_why = why;
  d.order_bad.store(true, std::memory_order_release);
  if (!d.order_logged) {
    d.order_logged = true;
    QLOG(ANDROID_LOG_ERROR,
         "XR dl order refused: %s (xr1 queue 0x%llx, last signalled serial %llu); no further XR-1 signal on this device, "
         "D1 off for this and every later session on it",
         quest_dl::Xr1Order::Name(why), (unsigned long long)d.order.Queue(), (unsigned long long)d.order.Last());
  }
}

// BeginGuestCopy (ring_mutex held), the ring copy into `slot` is handed out: the signal while armed.
void DlArmCopy(Slot& slot, GuestCopy* out) {
  DlDev& d = DlD();
  slot.dl_signal = false;
  slot.dl_xr1_ns = 0;
  slot.dl_end_ticks = 0;
  slot.dl_allow_done = false;
  if (!d.arm || !d.tl) return;
  if (!d.order.Begin()) {  // a second copy before the first one's EndGuestCopy (two paint threads)
    DlOrderBadLocked(quest_dl::Xr1Order::kConcurrent);
    return;
  }
  slot.dl_signal = true;
  out->xr1_tl = d.tl;
  out->xr1_value = slot.serial;
}

// EndGuestCopy of a ring copy (ring_mutex held; `queue`: GuestCopy::queue, the VkQueue the caller submitted to).
void DlEndCopy(Slot& slot, uint64_t queue, bool submitted) {
  DlDev& d = DlD();
  if (d.launched && submitted) {
    const int64_t now = M29MonoNs();
    slot.dl_xr1_ns = now;
    d.last_xr1_ns.store(now, std::memory_order_relaxed);
    // RDR1 DeadlineTracker::captured: the next capture after a nothing-newer latch (12 ms rule)
    const int64_t due = d.nothing_due.exchange(0, std::memory_order_acq_rel);
    const int v = quest_dl::DlNothingVerdict(due, now);
    if (v == 1) d.miss.fetch_add(1, std::memory_order_relaxed);
    if (v == 0) d.miss_dropped.fetch_add(1, std::memory_order_relaxed);
  }
  if (!slot.dl_signal) return;
  const int r = d.order.End(true, submitted, queue, slot.serial);
  if (d.order.Queue()) d.queue.store(d.order.Queue(), std::memory_order_relaxed);
  if (!submitted) slot.dl_signal = false;  // (EndGuestCopy frees the slot)
  if (r != quest_dl::Xr1Order::kOk) {
    slot.dl_signal = false;
    DlOrderBadLocked(r);
  }
}

// FinishSlotWrite (ring_mutex held; UpdateFinishedWrites or the D1 reap) of a slot whose XR-1 carried the signal: the
// XR-1 GPU end ticks of this write (its xr_ts pair was just read by XrTsGuestFinished), for the allowance. The pair is
// left for D0's DtXr1Gpu (which consumes it) when the trace is on; otherwise consumed here (no stale reuse).
void DlNoteXr1End(Slot& slot, int index) {
  XrTsPairs& pairs = XrTs1();
  if (!pairs.last_ok || pairs.last_index != index) return;
  slot.dl_end_ticks = pairs.last_end;
  if (!DtOn()) pairs.last_ok = false;
}

// The XR thread's per-frame read of the device side (no lock: atomics).
bool DlOrderBad() { return DlD().order_bad.load(std::memory_order_acquire); }

// BeforeDestroyDevice (XR thread joined, ring_mutex held, after DeviceWaitIdle): xr1_tl and the bookkeeping go; a
// re-created device starts clean (its CreateVulkanDevice sets timeline_feature again).
void DlDeviceDestroyed() {
  DlDev& d = DlD();
  if (d.tl && d.DestroySemaphore && S().device) d.DestroySemaphore(S().device, d.tl, nullptr);
  d.tl = VK_NULL_HANDLE;
  d.launched = d.arm = d.fns_loaded = false;
  d.CreateSemaphore = nullptr;
  d.DestroySemaphore = nullptr;
  d.GetCounter = nullptr;
  d.order = quest_dl::Xr1Order{};
  d.order_why = 0;
  d.order_logged = false;
  d.order_bad.store(false, std::memory_order_relaxed);
  d.last_xr1_ns.store(0, std::memory_order_relaxed);
  d.nothing_due.store(0, std::memory_order_relaxed);
  d.queue.store(0, std::memory_order_relaxed);
  g_dl_ts.store(false, std::memory_order_relaxed);
}
