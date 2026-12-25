// The delivery trace, part 2 - the device-level pieces. Included by quest_xr.cpp inside namespace quest_xr { namespace
// { after xr_ts.inc (it uses XrTsDev's query PFNs, timestamp period and valid bits). Nothing here runs unless
// debug.gta4.xr_dtrace 1 (DtOn()):
//  * VK_EXT_calibrated_timestamps (DtDeviceExtension, CreateVulkanDevice): enabled only when offered; the supported
//    time domains are logged (calib= of the launch line). Host domain CLOCK_MONOTONIC when offered, else
//    CLOCK_MONOTONIC_RAW mapped to MONOTONIC with the 1 Hz raw -> mono offset sample. Not offered: the fence-anchored
//    minimum filter (XR-1 / XR-2 fences, recorder query reads) is the mapping.
//  * Recorder frame GPU timestamps ([ADD]: gta4_native has none outside its full GPU profiler): one query pair per
//    recorder frame (TOP_OF_PIPE right after vkBeginCommandBuffer - the renderer's one hook DtRecFrameBegin -, BOTTOM_OF_PIPE
//    right before vkEndCommandBuffer - the trace's vkEndCommandBuffer wrapper, DtWrapDevice: quest_dtrace.h -), a
//    pool of kDtRecTs pairs owned here, read without waiting by the dump thread (a pair is accepted only when its begin
//    is past the previous accepted end of its entry: a reused entry's stale "available" bits are never taken).
//    D0 crash fix: the stamps are recorded through the SDK table's vkCmdResetQueryPool / vkCmdWriteTimestamp
//    (DtWrapDevice hands them over: cmd tap -> stereo tape -> driver), never the driver's own (XrTsDev): the stereo
//    tape defers a frame's pool reset + vkBeginCommandBuffer to GtaVkPlay, and only its table entries put a command
//    into that deferred stream in order. Armed only after quest_dt::RecArmRun (the pool's VkDevice = the table's, the
//    command buffer's dispatch key = that device's; refusals counted), and the vkCmd* calls are made after DtDev::m is
//    released.
//  * The injection timeline (bit 1): one timeline semaphore, signalled by the recorder's next frame submit (an empty
//    batch on the recorder's own queue right after its frame submit, under the caller's queue lock: its first
//    synchronisation scope is every earlier command of that queue, i.e. exactly "after the recorder frame") or, after
//    30 ms without one, host-signalled by the watchdog - ONLY that semaphore, one owner per value (InjTimeline).
//  * The dump thread (nice 19): 10 Hz recorder query reads, 1 Hz clock samples, 1 Hz request-file check, the dumps.
// Locks (no thread of the game may wait on the nice-19 dump thread):
//  * DtDev::m: the recorder hook DtRecBegin and the device wrappers' DtRecEnd / DtRecSubmitScan / DtRecSubmit (any thread
//    that ends or submits a command buffer through the SDK's table: the recorder, its M1 tail, XR-1's paint thread; each
//    holds it for a table scan / an entry update), the XR thread's one-time DtEnsureDev at session create, and the
//    teardown. The dump thread NEVER takes it: a submitted
//    query entry is handed over by its atomic state (DtRecTryRead: CAS kDtRecSubmitted -> kDtRecReading, the read, then
//    kDtRecRead or back), and the calibration PFNs / period it reads are fixed while it runs (set by DtEnsureDev before
//    the thread starts, cleared by DtDeviceDestroyed after its join). Taken under it: only a try_lock of minf_mutex.
//  * DtDev::inj_m: bit 1 only (inj_ready). The watchdog (normal priority) holds it for its counter read + host signal;
//    the recorder's claim + empty submit (its queue lock held outside) only try_locks it (a miss: no claim this frame,
//    counted inj_claim_miss; the next submit or the watchdog serves the value). The XR thread takes it to make the
//    semaphore (once). Nothing is taken under it.
//  * DtShared::minf_mutex: every noter try_locks it (DtMinNote; a miss is counted minf_miss), the dump thread holds it
//    for a two-field copy.

constexpr int kDtRecTs = 32;  // recorder query pairs (entries reused every 32 recorder frames, ~0.9 s)
// Entry states: Free / Armed / Ended / Read change under DtDev::m (recorder threads); Submitted is stored with release
// under it; Reading belongs to the one thread whose CAS took it from Submitted (no lock: the dump thread).
enum DtRecState : int { kDtRecFree = 0, kDtRecArmed, kDtRecEnded, kDtRecSubmitted, kDtRecRead, kDtRecReading };

// Read once per process. No clocks, TLS updates or handoff writes in modes 0/1.
static unsigned Cm341Mode() {
  static const unsigned mode = []() -> unsigned {
    char text[PROP_VALUE_MAX]{};
    if (__system_property_get("debug.gta4.cx341", text)!=1) return 0u;
    return text[0]=='2' ? 2u : (text[0]=='1' ? 1u : 0u);
  }();
  return mode;
}
static bool Cm341On() { return Cm341Mode()!=0; }

struct DtDev {
  std::mutex m;      // recorder threads + setup / teardown (never the dump thread): the query pool, entry arming
  std::mutex inj_m;  // bit 1: the watchdog's claim + signal, the recorder's (try_lock) claim + submit
  std::atomic<bool> alive{false};
  bool loaded = false;
  PFN_vkGetCalibratedTimestampsEXT GetCalibrated = nullptr;
  int32_t host_domain = -1;  // VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT / _RAW_EXT, -1 none
  PFN_vkCreateSemaphore CreateSemaphore = nullptr;
  PFN_vkDestroySemaphore DestroySemaphore = nullptr;
  PFN_vkSignalSemaphore SignalSemaphore = nullptr;
  PFN_vkGetSemaphoreCounterValue GetCounter = nullptr;
  double period_ns = 0.0;
  uint32_t valid_bits = 0;
  // the wrapped SDK table (DtWrapDevice, the SDK's device creation; under m): its VkDevice and its vkCmd* entries for
  // the recorder stamps (the outermost layer: cmd tap -> stereo tape -> driver; D0 crash fix)
  VkDevice table_device = VK_NULL_HANDLE;
  PFN_vkCmdResetQueryPool TableResetQueryPool = nullptr;
  PFN_vkCmdWriteTimestamp TableWriteTimestamp = nullptr;
  // recorder timestamps
  VkQueryPool rec_pool = VK_NULL_HANDLE;
  bool rec_failed = false;
  struct RecTs {
    std::atomic<int> state{kDtRecFree};
    uint32_t token = 0;     // written while Free / Read (under m), read by the Reading owner
    uint32_t serial = 0;
    uint64_t prev_end = 0;  // the last accepted end tick of this entry (the Reading owner only)
    int64_t submit_ns = 0;
    std::atomic<uint64_t> cm349_edge{0};  // high: token, low: ns since Begin + 1
    uint16_t cm349_aux = 0;               // Submit -> Read via existing release/CAS
    void Reset() {
      cm349_edge.store(0, std::memory_order_relaxed);
      cm349_aux=0;
      state.store(kDtRecFree, std::memory_order_relaxed);
      token = serial = 0;
      prev_end = 0;
      submit_ns = 0;
    }
  } rec[kDtRecTs];
  std::atomic<uint32_t> rec_token{0};
  // the frames begun (under m): command buffer -> token / pose serial, found by DtRecEnd / DtRecSubmit (the renderer
  // carries no token: quest_dtrace.h); the newest token of a handle wins (a pool's buffer is reused frames later)
  struct Begun {
    uint64_t cb = 0;
    uint32_t token = 0, serial = 0;
    int64_t cm341_pre = 0, cm341_post = 0;
    int64_t cm349_begin = 0;
    bool cm349_unique = false;
  } begun[8];
  uint32_t begun_next = 0;
  std::atomic<uint32_t> begun_live{0};  // begun slots in use (0: the device wrappers only pass through)
  // injection timeline
  VkSemaphore inj_sem = VK_NULL_HANDLE;
  std::atomic<bool> inj_ready{false};  // inj_sem made (the recorder's first, lock-free test)
  bool inj_failed = false;
  quest_dt::InjTimeline inj;
  quest_dt::InjTrip trip;                // the watchdog's stall / fail test (under inj_m)
  std::atomic<uint32_t> inj_trip{0};     // bit 1's latched refusal (quest_dt::kInjTrip* / kInjSameQueue; 0 live)
  // threads
  std::thread dump, watchdog;
  std::atomic<bool> stop{false};
  bool dump_running = false, watchdog_running = false;
};
DtDev& DtD() {
  static DtDev* d = new DtDev();  // never freed (see DtShared)
  return *d;
}

inline int64_t DtMonoNs() { return M29MonoNs(); }

// GPU ticks -> CLOCK_MONOTONIC with the mapping in use (0: no mapping yet).
inline int64_t DtMapTicks(uint64_t ticks) {
  if (!ticks || !g_dt) return 0;
  if (DtS().source.load(std::memory_order_acquire) == quest_dt::kClkNone) return 0;
  return quest_dt::MapTicks(ticks, DtD().period_ns, DtS().offset_ns.load(std::memory_order_acquire));
}
// A fence / query of a GPU interval seen by the CPU at seen_ns (the minimum filter, any thread).
// try_lock (never waits: callers hold ring_mutex / DtDev::m); a miss drops this one observation of the filter.
inline void DtMinNote(int64_t seen_ns, uint64_t end_ticks) {
  if (!end_ticks || DtD().period_ns <= 0.0) return;
  DtShared& d = DtS();
  std::unique_lock<std::mutex> lock(d.minf_mutex, std::try_to_lock);
  if (!lock.owns_lock()) {
    d.minf_miss.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  d.minf.Note(seen_ns, end_ticks, DtD().period_ns);
}

// CreateVulkanDevice (InitMutex held), dtrace on: VK_EXT_calibrated_timestamps when offered (and not listed already);
// the supported time domains into DtS().calib.
void DtDeviceExtension(VkInstance instance, VkPhysicalDevice physical, std::vector<const char*>& extensions,
                       VkDeviceCreateInfo& augmented) {
  State& s = S();
  DtShared& d = DtS();
  auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
      s.vk_gipa(instance, "vkEnumerateDeviceExtensionProperties"));
  bool offered = false, listed = false;
  if (enumerate) {
    uint32_t count = 0;
    enumerate(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    enumerate(physical, nullptr, &count, available.data());
    for (const auto& e : available)
      if (!std::strcmp(e.extensionName, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) offered = true;
  }
  for (const char* e : extensions)
    if (!std::strcmp(e, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) listed = true;
  std::string domains;
  DtDev& v = DtD();
  v.host_domain = -1;
  if (offered) {
    auto get_domains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT>(
        s.vk_gipa(instance, "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"));
    uint32_t n = 0;
    std::vector<VkTimeDomainEXT> list;
    if (get_domains && get_domains(physical, &n, nullptr) == VK_SUCCESS && n && n < 16) {
      list.resize(n);
      if (get_domains(physical, &n, list.data()) != VK_SUCCESS) list.clear();
      list.resize(std::min<size_t>(list.size(), n));
    }
    bool dev = false, mono = false, raw = false;
    for (VkTimeDomainEXT t : list) {
      const char* name = t == VK_TIME_DOMAIN_DEVICE_EXT                      ? "DEVICE"
                         : t == VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT           ? "CLOCK_MONOTONIC"
                         : t == VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_EXT       ? "CLOCK_MONOTONIC_RAW"
                         : t == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_EXT ? "QPC"
                                                                             : "OTHER";
      if (!domains.empty()) domains += ",";
      domains += name;
      dev = dev || t == VK_TIME_DOMAIN_DEVICE_EXT;
      mono = mono || t == VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT;
      raw = raw || t == VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_EXT;
    }
    if (dev && (mono || raw)) {
      v.host_domain = mono ? int32_t(VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT) : int32_t(VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_EXT);
      if (!listed) {
        extensions.push_back(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        augmented.enabledExtensionCount = uint32_t(extensions.size());
        augmented.ppEnabledExtensionNames = extensions.data();
      }
      d.calib_enabled.store(true, std::memory_order_release);
    } else {
      domains = (domains.empty() ? std::string("none") : domains) + ":no_device_host_pair";
    }
  } else {
    domains = "none:ext_not_offered";
  }
  quest_dt::CopyName(d.calib, sizeof(d.calib), domains.c_str());
  QLOG(ANDROID_LOG_WARN, "XR dtrace calib: %s %s (domains %s; host %s)", VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME,
       d.calib_enabled.load() ? "enabled" : "NOT enabled (fence-anchored min filter)", d.calib,
       v.host_domain == int32_t(VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT)       ? "CLOCK_MONOTONIC"
       : v.host_domain == int32_t(VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_EXT) ? "CLOCK_MONOTONIC_RAW -> MONOTONIC (1 Hz offset)"
                                                                          : "none");
}

// CreateVulkanDevice: the layout of this launch (the launch line's prio=).
void DtNoteLayout(const char* name) { quest_dt::CopyName(DtS().prio, sizeof(DtS().prio), name); }

// The launch line once both queues were seen (EndGuestCopy / DtRecSubmit; any thread).
void DtNoteQueue(bool xr1, uint64_t queue) {
  if (!queue) return;
  DtShared& d = DtS();
  (xr1 ? d.xr1_queue : d.rec_queue).store(queue, std::memory_order_release);
  const uint64_t a = d.xr1_queue.load(std::memory_order_acquire), b = d.rec_queue.load(std::memory_order_acquire);
  if (a && b && !d.queues_logged.exchange(true)) {
    char line[256];
    quest_dt::FormatQueuesLine(line, sizeof(line), a, b, d.prio, d.calib);
    QLOG(ANDROID_LOG_WARN, "%s", line);
  }
}

// The XR thread at session create (s.device set): device-level PFNs, the timestamp period (XrTsEnsureDevice).
bool DtEnsureDev() {
  DtDev& v = DtD();
  std::lock_guard<std::mutex> lock(v.m);
  if (v.loaded) return v.alive.load();
  State& s = S();
  if (!s.device) return false;
  v.loaded = true;
  const auto fn = [&](const char* a, const char* b) {
    PFN_vkVoidFunction f = s.vk.gdpa(s.device, a);
    if (!f && b) f = s.vk.gdpa(s.device, b);
    return f;
  };
  if (DtS().calib_enabled.load())
    v.GetCalibrated = reinterpret_cast<PFN_vkGetCalibratedTimestampsEXT>(
        fn("vkGetCalibratedTimestampsEXT", "vkGetCalibratedTimestampsKHR"));
  v.CreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(fn("vkCreateSemaphore", nullptr));
  v.DestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(fn("vkDestroySemaphore", nullptr));
  v.SignalSemaphore = reinterpret_cast<PFN_vkSignalSemaphore>(fn("vkSignalSemaphore", "vkSignalSemaphoreKHR"));
  v.GetCounter = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(
      fn("vkGetSemaphoreCounterValue", "vkGetSemaphoreCounterValueKHR"));
  const bool ts = XrTsEnsureDevice();
  v.period_ns = ts ? XrTsDev().period_ns : 0.0;
  v.valid_bits = ts ? XrTsDev().valid_bits : 0;
  v.alive.store(true, std::memory_order_release);
  QLOG(ANDROID_LOG_WARN, "XR dtrace device: timestamps %s (period %.3f ns, valid bits %u), calibrated %s, timeline fns %s",
       ts ? "ok" : "UNAVAILABLE (no GPU times)", v.period_ns, v.valid_bits, v.GetCalibrated ? "ok" : "none",
       v.CreateSemaphore && v.SignalSemaphore && v.GetCounter ? "ok" : "missing");
  return true;
}

// ---- XR-1 (paint thread / either thread under ring_mutex) ----

// EndGuestCopy of a submitted copy (ring_mutex held): t = the xr1 stamp's time (0: off -> own clock).
void DtXr1Submitted(const Slot& slot, int index, uint64_t queue, int64_t t) {
  quest_dt::PairEv e = DtEv(slot.pose.serial, quest_dt::kEvXr1, t ? t : DtMonoNs());
  e.a = slot.serial;
  e.b = uint64_t(index);
  e.c = queue;
  DtPair(quest_dt::kRingPaint, e);
  DtNoteQueue(true, queue);
}
// UpdateFinishedWrites (ring_mutex held), right after XrTsGuestFinished: XR-1 of `slot` finished; seen_ns = the gpu
// stamp (the fence seen signalled), 0 -> own clock. Its GPU interval when its xr_ts pair was just read.
void DtXr1Gpu(const Slot& slot, int index, int64_t seen_ns) {
  if (!seen_ns) seen_ns = DtMonoNs();
  quest_dt::PairEv e = DtEv(slot.pose.serial, quest_dt::kEvXr1Gpu, seen_ns);
  e.a = slot.serial;
  XrTsPairs& pairs = XrTs1();
  if (pairs.last_ok && pairs.last_index == index) {
    pairs.last_ok = false;  // (consumed)
    e.b = pairs.last_begin;
    e.c = pairs.last_end;
    e.d = uint64_t(DtMapTicks(pairs.last_begin));
    e.e = uint64_t(DtMapTicks(pairs.last_end));
    DtMinNote(seen_ns, pairs.last_end);
  }
  DtPair(quest_dt::kRingXr, e);
}

// ---- recorder frame GPU timestamps (recorder thread / its M1 tail under DtDev::m; the dump thread lock-free) ----

bool DtRecPoolLocked() {
  DtDev& v = DtD();
  if (v.rec_pool) return true;
  if (v.rec_failed || !v.alive.load() || v.period_ns <= 0.0) return false;
  XrTsDevice& t = XrTsDev();
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 2 * kDtRecTs;
  if (!t.CreateQueryPool || t.CreateQueryPool(S().device, &info, nullptr, &v.rec_pool) != VK_SUCCESS) {
    v.rec_pool = VK_NULL_HANDLE;
    v.rec_failed = true;
    QLOG(ANDROID_LOG_ERROR, "XR dtrace: recorder query pool failed; no recorder GPU times");
    return false;
  }
  return true;
}

// Entry i read without waiting, by whichever thread's CAS takes it Submitted -> Reading (no lock; the recorder calls it
// under DtDev::m, the dump thread without). true when its pair was taken (an event written; the entry Read), else the
// entry goes back to Submitted. The pool exists: Submitted was stored (release) after it was made.
bool DtRecTryRead(int i, int64_t now) {
  DtDev& v = DtD();
  DtDev::RecTs& r = v.rec[i];
  int expected = kDtRecSubmitted;
  if (!r.state.compare_exchange_strong(expected, kDtRecReading, std::memory_order_acquire, std::memory_order_relaxed))
    return false;
  uint64_t raw[4] = {};
  const VkResult res = XrTsDev().GetQueryPoolResults(S().device, v.rec_pool, uint32_t(2 * i), 2, sizeof(raw), raw,
                                                     2 * sizeof(uint64_t),
                                                     VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
  const uint64_t b = raw[0], e = raw[2];
  // (not available yet, or the previous use's values: the GPU has not reset this entry yet)
  if ((res != VK_SUCCESS && res != VK_NOT_READY) || !raw[1] || !raw[3] || b <= r.prev_end || e < b) {
    r.state.store(kDtRecSubmitted, std::memory_order_release);
    return false;
  }
  r.prev_end = e;
  DtMinNote(now, e);
  if (HgOn()) [[unlikely]] HgNoteRecGpu(r.token, DtMapTicks(b));  // The first gate's GPU begin
  quest_dt::PairEv ev = DtEv(r.serial, quest_dt::kEvRecGpu, now);
  if (Cm341Mode()==2u && !ev.aux) ev.aux=r.cm349_aux;
  ev.a = r.token;
  ev.b = b;
  ev.c = e;
  ev.d = uint64_t(DtMapTicks(b));
  ev.e = uint64_t(DtMapTicks(e));
  DtPair(quest_dt::kRingRec, ev);
  DtS().rec_ts_ok.fetch_add(1, std::memory_order_relaxed);
  r.state.store(kDtRecRead, std::memory_order_release);
  return true;
}

// The newest begun frame of `cb` (DtDev::m held); false: none (begun before the trace's device, or a foreign buffer).
bool DtRecFindLocked(VkCommandBuffer cb, uint32_t* token, uint32_t* serial) {
  DtDev& v = DtD();
  const uint64_t key = uint64_t(reinterpret_cast<uintptr_t>(cb));
  const DtDev::Begun* best = nullptr;
  for (const DtDev::Begun& b : v.begun)
    if (b.token && b.cb == key && (!best || int32_t(b.token - best->token) > 0)) best = &b;
  if (!best) return false;
  *token = best->token;
  *serial = best->serial;
  return true;
}

// A recorder frame whose stamps were refused (DtRecBegin, DtDev::m held): counted; the first of each kind logged with
// the handles the test saw (no vkCmd* was issued).
void DtRecRefused(uint32_t why, const quest_dt::RecArmIn& in) {
  DtShared& d = DtS();
  d.rec_ts_refused.fetch_add(1, std::memory_order_relaxed);
  d.rec_ts_refused_why.store(why, std::memory_order_relaxed);
  const uint32_t bit = 1u << (why & 31u);
  if (d.rec_ts_refused_logged.fetch_or(bit, std::memory_order_relaxed) & bit) return;
  QLOG(ANDROID_LOG_WARN,
       "XR dtrace: recorder stamps refused (%s): cb=0x%llx alive=%d table=%d pool_device=0x%llx table_device=0x%llx "
       "cb_key=0x%llx device_key=0x%llx; counted (refused in the 5 s line), nothing recorded",
       quest_dt::RecArmName(why), (unsigned long long)in.cb, int(in.alive), int(in.table),
       (unsigned long long)in.pool_device, (unsigned long long)in.table_device, (unsigned long long)in.cb_key,
       (unsigned long long)in.device_key);
}

// The real recorder tags the guest image and begins a single frame before
// reaching kSHandoff (just before Deferred/PutCall). End runs on GtaVkPlay.
// Never use the pose serial alone: gate timeouts can repeat it. A 32-bit token
// guards the marker across entry reuse. No spinning, waiting, callbacks or
// Vulkan operations here. Only the recorder writes from its own TLS.
static_assert(std::atomic<uint64_t>::is_always_lock_free, "a lock-free 64-bit marker is needed");
struct Cm349Local {
  uint32_t token, serial;
  uint64_t seq, cb;
  int64_t begin;
};
static thread_local Cm349Local t_cm349{};
static constexpr uint32_t k349Tag = UINT32_MAX, k349Repeat = UINT32_MAX-1u, k349Range = UINT32_MAX-2u;
static void Cm349Handoff() noexcept {
  const auto& t=t_cm349;
  if (!t.token) return;
  const bool measure412=cx412::on.load(std::memory_order_relaxed);
  cx412::Cpu end412{};
  if (measure412) [[unlikely]] end412=cx412::Sample();
  const int64_t h=DtMonoNs();
  const uint64_t key=uint64_t(t.token)<<32;
  auto& cell=DtD().rec[t.token % kDtRecTs].cm349_edge;
  uint32_t d=k349Tag;
  if (t.cb && t.serial && t.seq && t.serial==t_dt_tag_serial && t.seq==t_dt_tag_seq) {
    d=t.begin>0 && h>=t.begin && h-t.begin<int64_t(k349Range)-1 ?
        uint32_t(h-t.begin)+1u : k349Range;
  }
  uint64_t old=key;
  const bool written412=cell.compare_exchange_strong(old,key|d,std::memory_order_release,std::memory_order_relaxed);
  if (measure412) [[unlikely]] cx412::Hand(t.token,written412 && d<k349Range,h,end412);
  if (!written412 && uint32_t(old>>32)==t.token) {
    // Never store into an entry that has moved on to another token.
    cell.compare_exchange_strong(old,key|k349Repeat,std::memory_order_release,std::memory_order_relaxed);
  }
}
// Called under DtDev::m at Submit. Preserve all four stamps as-is.
// The sole extra payload is kEvRecGpu.aux. Zero = off; valid = floor((end0-H)/1us)+1.
// 65529..65535 are reserved reasons. Rounding is downward, never saturate.
static uint16_t Cm349Code(const DtDev::Begun& b, const DtDev::RecTs& r,
                          VkCommandBuffer cb, VkQueue queue, uint32_t site,
                          int64_t sub0, int64_t sub1, int64_t now) {
  if (site!=1u) return 65532u;
  const uint64_t q=uint64_t(reinterpret_cast<uintptr_t>(queue));
  if (!q || DtS().rec_queue.load(std::memory_order_acquire)!=q) return 65529u;
  if (!cb || !b.serial || !b.token || b.cb!=uint64_t(reinterpret_cast<uintptr_t>(cb)) ||
      r.token!=b.token || r.serial!=b.serial || !b.cm349_unique) return 65534u;
  const uint64_t v=r.cm349_edge.load(std::memory_order_acquire);
  const uint32_t raw=uint32_t(v);
  if (uint32_t(v>>32)!=b.token || raw==k349Tag) return 65534u;
  if (!raw) return 65535u;
  if (raw==k349Repeat) return 65533u;
  if (raw==k349Range) return 65530u;
  const int64_t start=b.cm349_begin, end0=b.cm341_pre, end1=b.cm341_post;
  if (!(start>0 && start<=end0 && end0<=end1 && end1<=sub0 && sub0<=sub1 && sub1<=now) ||
      now-end0>=int64_t(UINT32_MAX) || end0-start<int64_t(raw-1u)) return 65531u;
  const int64_t us=(end0-start-int64_t(raw-1u))/1000;
  return us<65528 ? uint16_t(us+1) : uint16_t(65530u);
}

uint32_t DtRecBegin(VkCommandBuffer cb) {
  const bool watch349=Cm341Mode()==2u;
  if (watch349) t_cm349=Cm349Local{};  // even if this particular arm is refused
  DtDev& v = DtD();
  uint32_t token = v.rec_token.fetch_add(1, std::memory_order_relaxed) + 1;
  if (!token) token = v.rec_token.fetch_add(1, std::memory_order_relaxed) + 1;
  const bool measure412=watch349 && cx412::on.load(std::memory_order_relaxed);
  cx412::Cpu start412{};
  if (measure412) [[unlikely]] { cx412::r412={}; start412=cx412::Sample(); }
  const int64_t now = DtMonoNs();
  const int i = int(token % kDtRecTs);
  uint32_t arm = quest_dt::kArmNoCb;
  VkQueryPool pool = VK_NULL_HANDLE;
  PFN_vkCmdResetQueryPool reset = nullptr;
  PFN_vkCmdWriteTimestamp write = nullptr;
  {
    std::lock_guard<std::mutex> lock(v.m);
    DtDev::Begun& b = v.begun[v.begun_next++ % (sizeof(v.begun) / sizeof(v.begun[0]))];
    if (!b.token) v.begun_live.fetch_add(1, std::memory_order_release);
    b.cb = uint64_t(reinterpret_cast<uintptr_t>(cb));
    b.token = token;
    b.serial = t_dt_tag_serial;
    b.cm341_pre = b.cm341_post = 0;
    // The arming order (quest_dt::RecArmRun): command buffer, device part, SDK table, same VkDevice (the pool's =
    // the table's, the command buffer's dispatch key = that device's), then the pool (made only now), then the entry.
    quest_dt::RecArmIn in;
    in.cb = b.cb;
    in.alive = v.alive.load() && v.period_ns > 0.0;
    in.table = v.TableResetQueryPool && v.TableWriteTimestamp;
    in.pool_device = uint64_t(reinterpret_cast<uintptr_t>(S().device));
    in.table_device = uint64_t(reinterpret_cast<uintptr_t>(v.table_device));
    if (in.cb && in.alive && in.table && in.table_device) {  // (the keys are read only from live handles)
      in.cb_key = quest_dt::DispatchKey(in.cb);
      in.device_key = quest_dt::DispatchKey(in.table_device);
    }
    struct Ops {
      DtDev& v;
      int i;
      int64_t now;
      bool MakePool() { return DtRecPoolLocked(); }
      bool EntryUnread() {
        DtRecTryRead(i, now);  // its previous use, if still Submitted: read it now (no wait)
        const int st = v.rec[i].state.load(std::memory_order_acquire);
        return st == kDtRecSubmitted || st == kDtRecReading;  // (or the dump thread is reading it right now)
      }
    } ops{v, i, now};
    arm = quest_dt::RecArmRun(in, ops);
    if (arm == quest_dt::kArmOk) {
      DtDev::RecTs& r = v.rec[i];
      r.token = token;
      r.state.store(kDtRecArmed, std::memory_order_relaxed);
      r.serial = t_dt_tag_serial;
      r.submit_ns = 0;
      if (watch349) {
        b.cm349_begin=now;
        b.cm349_unique=true;
        for (auto& other:v.begun) if (&other!=&b && other.token && other.cb==b.cb) {
          other.cm349_unique=b.cm349_unique=false;
        }
        r.cm349_aux=65535u;
        r.cm349_edge.store(uint64_t(token)<<32,std::memory_order_release);
        t_cm349=Cm349Local{token,b.serial,t_dt_tag_seq,b.cb,now};
      }
      pool = v.rec_pool;
      reset = v.TableResetQueryPool;
      write = v.TableWriteTimestamp;
    } else if (arm == quest_dt::kArmBusy) {
      DtS().rec_ts_skipped.fetch_add(1, std::memory_order_relaxed);  // still unread: no timestamps this frame
    } else {
      DtRecRefused(arm, in);
    }
  }
  // Outside DtDev::m (the table's stereo tape may queue them into its deferred stream; nothing of the trace is held
  // while the game's layers run). The entry is Armed: only this frame's vkEndCommandBuffer / vkQueueSubmit (later on
  // this thread or the M1 tail) touch it next.
  if (arm == quest_dt::kArmOk) {
    if (measure412) [[unlikely]] cx412::Begin(token,t_cm349.serial,t_cm349.seq,t_cm349.cb,now,start412);
    reset(cb, pool, uint32_t(2 * i), 2);
    write(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, uint32_t(2 * i));
  }
  const bool armed = arm == quest_dt::kArmOk;
  quest_dt::PairEv e = DtEv(t_dt_tag_serial, quest_dt::kEvRecBegin, now, armed ? 1 : 0);
  e.a = token;
  e.b = uint64_t(reinterpret_cast<uintptr_t>(cb));
  e.c = t_dt_tag_seq;
  DtPair(quest_dt::kRingRec, e);
  return token;
}

// The vkEndCommandBuffer wrapper, before the real call (any command buffer; only a begun recorder frame's gets a stamp).
// D0 crash fix: the stamp goes through the SDK table's vkCmdWriteTimestamp (as the begin's), after DtDev::m is released;
// an entry is Armed only when DtRecBegin's RecArmRun passed for this command buffer.
// Diagnostic only. Read once per process, called only by D0 hooks.
// Both words are zero unless all 4 stamped edges are available for this token.
// Each unsigned interval is measured back from D0's usual submit event time.
// Bias by 1 ns to distinguish an actual zero interval from a missing field.
static void Cm341Pack(quest_dt::PairEv& e, int64_t end0, int64_t end1, int64_t sub0, int64_t sub1) {
  if (!(end0>0 && end0<=end1 && end1<=sub0 && sub0<=sub1 && sub1<=e.t) ||
      e.t-end0 >= int64_t(UINT32_MAX)) return;
  auto ago=[&](int64_t t){return uint64_t(e.t-t)+1u;};
  e.d=ago(end0)|(ago(end1)<<32);
  e.e=ago(sub0)|(ago(sub1)<<32);
}

void DtRecEnd(VkCommandBuffer cb, uint32_t* stamp341) {
  DtDev& v = DtD();
  VkQueryPool pool = VK_NULL_HANDLE;
  PFN_vkCmdWriteTimestamp write = nullptr;
  int i = 0;
  {
    std::lock_guard<std::mutex> lock(v.m);
    uint32_t token = 0, serial = 0;
    if (!DtRecFindLocked(cb, &token, &serial)) return;
    if (stamp341) *stamp341=token;
    i = int(token % kDtRecTs);
    DtDev::RecTs& r = v.rec[i];
    if (!cb || !v.rec_pool || !v.TableWriteTimestamp || r.state.load(std::memory_order_relaxed) != kDtRecArmed ||
        r.token != token)
      return;
    pool = v.rec_pool;
    write = v.TableWriteTimestamp;
    // (Ended before the write below: this thread's real End and the frame's submit come only after it returns)
    r.state.store(kDtRecEnded, std::memory_order_relaxed);
  }
  write(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, uint32_t(2 * i + 1));
}

// After the recorder's vkQueueSubmit of `cb` returned VK_SUCCESS, the caller still holding that queue's lock
// (DtRecSubmitScan: the vkQueueSubmit wrapper). site: 0 the recorder thread (sync submit), 1 another (the M1 tail).
void DtRecSubmit(VkCommandBuffer cb, VkQueue queue, uint32_t site,
                 int64_t sub0, int64_t sub1) {
  int64_t end0=0, end1=0;
  DtDev& v = DtD();
  const int64_t now = DtMonoNs();
  uint32_t serial = 0, token = 0;
  {
    std::lock_guard<std::mutex> lock(v.m);
    if (DtRecFindLocked(cb, &token, &serial)) {  // (the begin's pose serial, also when no timestamps were armed)
      for (DtDev::Begun& b : v.begun)  // (submitted: this frame of the handle is done)
        if (b.token == token) {
          end0=b.cm341_pre;
          end1=b.cm341_post;
          if (Cm341Mode()==2u) {
            auto& rr=v.rec[token % kDtRecTs];
            // Ended entries are ours under m. Never access non-atomic fields
            // owned by a reader (or by an unread prior use of this slot).
            if (rr.state.load(std::memory_order_relaxed)==kDtRecEnded && rr.token==token)
              rr.cm349_aux=Cm349Code(b,rr,cb,queue,site,sub0,sub1,now);
          }
          b = DtDev::Begun{};
          v.begun_live.fetch_sub(1, std::memory_order_release);
        }
    }
    DtDev::RecTs& r = v.rec[token % kDtRecTs];
    const int st = r.state.load(std::memory_order_relaxed);
    // (Submitted / Reading: an older token whose entry this frame could not arm; its fields are not ours to read)
    if (token && (st == kDtRecEnded || st == kDtRecArmed) && r.token == token) {
      if (st == kDtRecEnded) {
        r.submit_ns = now;
        r.state.store(kDtRecSubmitted, std::memory_order_release);  // (hands the entry to the readers)
      } else {
        r.state.store(kDtRecFree, std::memory_order_relaxed);  // no end stamp was written: nothing to read
      }
    }
  }
  // Injection bit 1: the newest requested value, signalled by an empty batch on this queue (after the frame). The
  // recorder never waits for the watchdog (try_lock); nothing is claimed once bit 1 tripped (the watchdog then serves
  // what is outstanding).
  uint64_t signalled = 0;
  if (v.inj_ready.load(std::memory_order_acquire) && !v.inj_trip.load(std::memory_order_acquire)) [[unlikely]] {
    std::unique_lock<std::mutex> lock(v.inj_m, std::try_to_lock);
    if (!lock.owns_lock()) DtS().inj_claim_miss.fetch_add(1, std::memory_order_relaxed);
    // (D0 crash fix audit: the semaphore is S().device's; the batch goes on `queue`, a queue of the wrapped table's
    // device. Another device: no claim, the watchdog host-signals what is outstanding.)
    if (lock.owns_lock() && v.alive.load() && v.inj_sem && v.table_device && v.table_device == S().device) {
      const uint64_t value = v.inj.ClaimForGpu();
      if (value) {
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        timeline.signalSemaphoreValueCount = 1;
        timeline.pSignalSemaphoreValues = &value;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.pNext = &timeline;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &v.inj_sem;
        const bool ok = S().vk.QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
        v.inj.GpuSubmitted(value, ok);
        quest_dt::PairEv ie = DtEv(serial, quest_dt::kEvInj, DtMonoNs(), ok ? 2 : 4);
        ie.a = value;
        ie.c = uint64_t(std::max<int64_t>(0, now - v.inj.RequestNs()));
        DtPair(quest_dt::kRingRec, ie);
        (ok ? DtS().inj_gpu : DtS().inj_fail).fetch_add(1, std::memory_order_relaxed);
        if (ok) signalled = value;
      }
    }
  }
  quest_dt::PairEv e = DtEv(serial, quest_dt::kEvRecSubmit, now, uint16_t(site));
  e.a = token;
  e.b = uint64_t(reinterpret_cast<uintptr_t>(queue));
  e.c = signalled;
  if (sub0) Cm341Pack(e,end0,end1,sub0,sub1);
  DtPair(quest_dt::kRingRec, e);
  DtNoteQueue(false, uint64_t(reinterpret_cast<uintptr_t>(queue)));
}

// ---- the device wrappers (installed by DtWrapDevice at the SDK's device creation, xr_dtrace 1 only) ----

PFN_vkEndCommandBuffer g_dt_real_end = nullptr;
PFN_vkQueueSubmit g_dt_real_submit = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL DtEndCommandBufferHook(VkCommandBuffer cb) {
  uint32_t token341=0;
  if (DtD().begun_live.load(std::memory_order_acquire)) DtRecEnd(cb, Cm341On()?&token341:nullptr);
  if (!token341) return g_dt_real_end(cb);
  const uint64_t key412=uint64_t(reinterpret_cast<uintptr_t>(cb));
  const bool measure412=cx412::on.load(std::memory_order_relaxed) && cx412::Match(token341,key412);
  cx412::Cpu finish412{};
  if (measure412) [[unlikely]] finish412=cx412::Sample();
  const int64_t t0=DtMonoNs();
  const VkResult result=g_dt_real_end(cb);
  const int64_t t1=DtMonoNs();
  if (measure412) [[unlikely]] cx412::Finish(token341,key412,t0,finish412,result==VK_SUCCESS);
  if (result==VK_SUCCESS) {
    DtDev& v=DtD();
    std::lock_guard<std::mutex> lock(v.m);
    for (auto& b:v.begun) if (b.token==token341 && b.cb==uint64_t(reinterpret_cast<uintptr_t>(cb))) {
      if (!b.cm341_pre && !b.cm341_post) { b.cm341_pre=t0; b.cm341_post=t1; }
      else b.cm341_pre=b.cm341_post=-1; // reject a repeated End
      break;
    }
  }
  return result;
}

// After a successful vkQueueSubmit (the caller's queue lock still held): each submitted command buffer that is a begun
// recorder frame gets DtRecSubmit (its submit event, the bit-1 empty batch right behind it on this queue).
void DtRecSubmitScan(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, int64_t t0, int64_t t1) {
  for (uint32_t i = 0; i < count; ++i)
    for (uint32_t k = 0; submits[i].pCommandBuffers && k < submits[i].commandBufferCount; ++k) {
      const VkCommandBuffer cb = submits[i].pCommandBuffers[k];
      bool begun = false;
      {
        std::lock_guard<std::mutex> lock(DtD().m);
        uint32_t token = 0, serial = 0;
        begun = DtRecFindLocked(cb, &token, &serial);
      }
      if (begun) DtRecSubmit(cb, queue, t_dt_tag_seq ? 0u : 1u, t0, t1);  // (the recorder thread tags; the M1 tail's does not)
    }
}

VKAPI_ATTR VkResult VKAPI_CALL DtQueueSubmitHook(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                                  VkFence fence) {
  const bool measure=Cm341On() && submits && DtD().begun_live.load(std::memory_order_acquire);
  const int64_t t0=measure?DtMonoNs():0;
  const VkResult result = g_dt_real_submit(queue, count, submits, fence);
  const int64_t t1=measure?DtMonoNs():0;
  if (result == VK_SUCCESS && submits && DtD().begun_live.load(std::memory_order_acquire))
    DtRecSubmitScan(queue, count, submits, t0, t1);
  return result;
}

// DtWrapDevice (the SDK's device creation, before any frame): the slots now point at the wrappers. One device at a time
// (a re-created device re-wraps; the real pointers are that device's). D0 crash fix: the table's device and its
// vkCmdResetQueryPool / vkCmdWriteTimestamp (the values in the table now: the last installer, after the stereo hooks and
// the cmd tap) are kept for the recorder stamps; a slot that already holds the trace's wrapper is not wrapped again
// (its "real" pointer would be the wrapper itself: endless recursion).
void DtInstallWrappers(VkDevice device, PFN_vkEndCommandBuffer* end_command_buffer, PFN_vkQueueSubmit* queue_submit,
                       PFN_vkCmdResetQueryPool cmd_reset_query_pool, PFN_vkCmdWriteTimestamp cmd_write_timestamp) {
  if (*end_command_buffer == DtEndCommandBufferHook || *queue_submit == DtQueueSubmitHook) {
    QLOG(ANDROID_LOG_ERROR, "XR dtrace: the SDK table is wrapped already; not wrapped again");
    return;
  }
  {
    DtDev& v = DtD();
    std::lock_guard<std::mutex> lock(v.m);
    v.table_device = device;
    v.TableResetQueryPool = cmd_reset_query_pool;
    v.TableWriteTimestamp = cmd_write_timestamp;
  }
  g_dt_real_end = *end_command_buffer;
  g_dt_real_submit = *queue_submit;
  *end_command_buffer = DtEndCommandBufferHook;
  *queue_submit = DtQueueSubmitHook;
  QLOG(ANDROID_LOG_WARN, "XR dtrace: vkEndCommandBuffer / vkQueueSubmit wrapped (the recorder frame's end stamp and "
       "submit; other command buffers pass through); recorder stamps through the SDK table's vkCmd* (device %p, "
       "reset %s, timestamp %s; the trace's device %p)", static_cast<void*>(device),
       cmd_reset_query_pool ? "ok" : "MISSING", cmd_write_timestamp ? "ok" : "MISSING",
       static_cast<void*>(S().device));
}

// Dump thread, 10 Hz: every submitted entry read without waiting (no lock: the Vulkan reads never hold DtDev::m).
void DtRecPoll() {
  DtDev& v = DtD();
  if (!v.alive.load(std::memory_order_acquire)) return;
  const int64_t now = DtMonoNs();
  for (int i = 0; i < kDtRecTs; ++i) DtRecTryRead(i, now);
}

// ---- the injection timeline (bit 1) ----

void DtWatchdogLoop();
// XR thread, when bit 1 is first wanted: the semaphore (+ the watchdog). false: refused (kInjNoTimeline).
bool DtEnsureInjTimeline() {
  DtDev& v = DtD();
  {
    std::lock_guard<std::mutex> lock(v.inj_m);
    if (v.inj_sem) return true;
    if (v.inj_failed || !v.alive.load() || !v.CreateSemaphore || !v.SignalSemaphore || !v.GetCounter) {
      v.inj_failed = true;
      return false;
    }
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    // (a re-created device: start above every value of the previous semaphore, so nothing old stays outstanding)
    type.initialValue = std::max(v.inj.Requested(), v.inj.Claimed());
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    VkSemaphore sem = VK_NULL_HANDLE;
    if (v.CreateSemaphore(S().device, &info, nullptr, &sem) != VK_SUCCESS || !sem) {
      v.inj_failed = true;
      QLOG(ANDROID_LOG_ERROR, "XR dtrace inject: timeline semaphore create failed; bit 1 refused");
      return false;
    }
    v.inj_sem = sem;
    v.inj_ready.store(true, std::memory_order_release);
  }
  if (!v.watchdog_running) {
    v.watchdog_running = true;
    v.watchdog = std::thread(DtWatchdogLoop);
  }
  QLOG(ANDROID_LOG_WARN, "XR dtrace inject: timeline ready (recorder next frame submit signals, watchdog %lld ms)",
       (long long)(quest_dt::kInjWatchdogNs / 1000000));
  return true;
}

// Bit 1's trip latch (any thread; the first caller logs the one "XR dtrace inject trip" line). Bit 1 stays off for the
// session (DtDeviceDestroyed clears it): DtInjRequest / DtInjValue refuse, the recorder claims nothing more, the
// presenter re-resolves its bits (ResolveInject bit1_trip).
void DtInjTripLatch(uint32_t why, uint64_t counter) {
  DtDev& v = DtD();
  uint32_t expected = 0;
  if (!v.inj_trip.compare_exchange_strong(expected, why, std::memory_order_acq_rel)) return;
  QLOG(ANDROID_LOG_ERROR,
       "XR dtrace inject trip: bit 1 off for the session (%s; requested %llu claimed %llu gpu %llu counter %llu "
       "fail %llu)", quest_dt::InjRefuseName(why), (unsigned long long)v.inj.Requested(),
       (unsigned long long)v.inj.Claimed(), (unsigned long long)v.inj.GpuLast(), (unsigned long long)counter,
       (unsigned long long)DtS().inj_fail.load());
}

// XR thread, an XR-2 submit under bit 1: the value it waits (the watchdog / recorder signal it). 0: refused.
uint64_t DtInjRequest() {
  DtDev& v = DtD();
  if (!v.inj_ready.load(std::memory_order_acquire) || v.inj_trip.load(std::memory_order_acquire)) return 0;
  const uint64_t value = v.inj.Request(DtMonoNs());
  DtS().inj_requests.fetch_add(1, std::memory_order_relaxed);
  return value;
}

void DtWatchdogLoop() {
  pthread_setname_np(pthread_self(), "GTA4DtWdog");
  DtDev& v = DtD();
  while (!v.stop.load(std::memory_order_acquire)) {
    bool outstanding = false;
    {
      std::lock_guard<std::mutex> lock(v.inj_m);
      if (v.alive.load() && v.inj_sem) {
        uint64_t counter = 0;
        if (v.GetCounter(S().device, v.inj_sem, &counter) != VK_SUCCESS) {
          DtInjTripLatch(quest_dt::kInjTripFail, 0);
        } else {
          outstanding = v.inj.Outstanding(counter);
          const int64_t now = DtMonoNs();
          // the fail-fast trip: the oldest outstanding value unreached > kInjTripNs, or any failure so far
          const uint32_t trip = v.trip.Step(counter, v.inj.Requested(), DtS().inj_fail.load(), now);
          if (trip) DtInjTripLatch(trip, counter);
          const uint64_t value = outstanding ? v.inj.ClaimForHost(counter, now) : 0;
          if (value) {
            VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
            signal.semaphore = v.inj_sem;
            signal.value = value;
            const bool ok = v.SignalSemaphore(S().device, &signal) == VK_SUCCESS;
            if (ok) {
              v.inj.HostSignalled(value);
            } else {
              v.inj.GpuSubmitted(value, false);  // owed: retried next loop
            }
            quest_dt::PairEv e = DtEv(0, quest_dt::kEvInj, now, ok ? 3 : 4);
            e.a = value;
            e.b = counter;
            e.c = uint64_t(std::max<int64_t>(0, now - v.inj.RequestNs()));
            DtPair(quest_dt::kRingXr, e);
            (ok ? DtS().inj_host : DtS().inj_fail).fetch_add(1, std::memory_order_relaxed);
          }
        }
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(outstanding ? 1 : 10));
  }
}

// ---- clocks (dump thread, 1 Hz) ----

int64_t DtClockNs(clockid_t id) {
  timespec ts{};
  clock_gettime(id, &ts);
  return int64_t(ts.tv_sec) * quest_dt::kSecNs + ts.tv_nsec;
}

void DtClockSample() {
  DtShared& d = DtS();
  DtDev& v = DtD();
  quest_dt::ClockRec c;
  const int64_t m1 = DtClockNs(CLOCK_MONOTONIC);
  c.raw_ns = DtClockNs(CLOCK_MONOTONIC_RAW);
  c.real_ns = DtClockNs(CLOCK_REALTIME);
  c.boot_ns = DtClockNs(CLOCK_BOOTTIME);
  const int64_t m2 = DtClockNs(CLOCK_MONOTONIC);
  c.mono_ns = m1 + (m2 - m1) / 2;
  c.raw_to_mono_ns = c.mono_ns - c.raw_ns;  // (raw read between m1 and m2)
  c.host_domain = -1;
  int32_t source = quest_dt::kClkNone;
  int64_t offset = 0;
  {
    // (no DtDev::m: GetCalibrated / host_domain / period_ns were set by DtEnsureDev before this thread started and are
    // cleared only after its join; the device outlives the thread the same way)
    if (v.alive.load(std::memory_order_acquire) && v.GetCalibrated && v.host_domain >= 0 && v.period_ns > 0.0) {
      VkCalibratedTimestampInfoEXT info[2] = {{VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT},
                                              {VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT}};
      info[0].timeDomain = VK_TIME_DOMAIN_DEVICE_EXT;
      info[1].timeDomain = VkTimeDomainEXT(v.host_domain);
      uint64_t ts[2] = {}, deviation = 0;
      if (v.GetCalibrated(S().device, 2, info, ts, &deviation) == VK_SUCCESS && ts[0]) {
        c.dev_ticks = ts[0];
        c.host_ns = int64_t(ts[1]);
        c.max_dev_ns = deviation;
        c.host_domain = v.host_domain;
        const bool mono = v.host_domain == int32_t(VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT);
        const int64_t host_mono = mono ? c.host_ns : c.host_ns + c.raw_to_mono_ns;
        offset = host_mono - int64_t(double(ts[0]) * v.period_ns);
        source = mono ? quest_dt::kClkCalibMono : quest_dt::kClkCalibRaw;
      }
    }
  }
  {
    std::lock_guard<std::mutex> lock(d.minf_mutex);
    if (d.minf.Have()) {
      c.minf_offset_ns = d.minf.Offset();
      c.minf_n = d.minf.Count();
    }
  }
  if (source == quest_dt::kClkNone && c.minf_n) {
    offset = c.minf_offset_ns;
    source = quest_dt::kClkMinFilter;
  }
  if (source != quest_dt::kClkNone) {
    d.offset_ns.store(offset, std::memory_order_release);
    d.source.store(source, std::memory_order_release);
  }
  c.offset_ns = d.offset_ns.load(std::memory_order_acquire);
  c.source = d.source.load(std::memory_order_acquire);
  d.clocks.Write(c);
}

// ---- the dump (dump thread) ----

std::atomic<uint32_t> g_dt_inject_now{0}, g_dt_pulse_now{0};  // the XR thread's current props (the header)

struct DtDumpState {
  uint64_t next[quest_dt::kSections] = {};
  uint64_t index = 0;
};

template <typename T, uint32_t N>
uint64_t DtDumpRing(const quest_dt::SeqRing<T, N>& ring, uint64_t& next, std::vector<uint8_t>& out, uint64_t* first,
                    uint64_t* lost, uint64_t* torn) {
  const uint64_t head = ring.Head();
  const quest_dt::ChunkPlan p = quest_dt::PlanChunk(next, head, N);
  *first = p.from;
  *lost = p.lost;
  *torn = 0;
  uint64_t n = 0;
  uint64_t idx = p.from;
  for (; idx < p.to; ++idx) {
    T rec;
    const int st = ring.Read(idx, &rec);
    if (st != quest_dt::kReadOk) {
      if (st == quest_dt::kReadTorn && head - idx <= quest_dt::kTailGrace) break;  // still being written: next dump
      rec = T{};
      if constexpr (std::is_same_v<T, quest_dt::FrameRec>) rec.frame = UINT64_MAX;
      if (st == quest_dt::kReadOverwritten) {
        ++*lost;
      } else {
        ++*torn;
      }
    }
    const size_t at = out.size();
    out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &rec, sizeof(T));
    ++n;
  }
  next = idx;
  return n;
}

void DtDump(DtDumpState& st, const char* why) {
  DtShared& d = DtS();
  DtDev& v = DtD();
  State& s = S();
  quest_dt::DumpHeader h;
  if (HgOn()) [[unlikely]] h.version = quest_dt::kVersionHg;  // kEvHgGate / kEvHgChunk may follow
  h.dump_index = ++st.index;
  h.launch_id = d.launch_id;
  h.mono_ns = DtClockNs(CLOCK_MONOTONIC);
  h.real_ns = DtClockNs(CLOCK_REALTIME);
  h.boot_ns = DtClockNs(CLOCK_BOOTTIME);
  h.raw_ns = DtClockNs(CLOCK_MONOTONIC_RAW);
  h.start_mono_ns = d.start_mono;
  h.xr1_queue = d.xr1_queue.load();
  h.rec_queue = d.rec_queue.load();
  h.same_queue = h.xr1_queue && h.rec_queue ? (h.xr1_queue == h.rec_queue ? 1u : 0u) : 2u;
  h.calib_enabled = d.calib_enabled.load() ? 1u : 0u;
  h.gpu_period_ns = v.period_ns;
  h.valid_bits = v.valid_bits;
  h.clock_source = d.source.load();
  h.clock_offset_ns = d.offset_ns.load();
  h.inject_bits = g_dt_inject_now.load();
  h.pulse = g_dt_pulse_now.load();
  quest_dt::CopyName(h.prio, sizeof(h.prio), d.prio);
  quest_dt::CopyName(h.calib, sizeof(h.calib), d.calib);
  std::vector<uint8_t> body;
  body.reserve(size_t(1) << 20);
  h.count[0] = DtDumpRing(d.frames, st.next[0], body, &h.first[0], &h.lost[0], &h.torn[0]);
  for (int r = 0; r < quest_dt::kRingCount; ++r)
    h.count[r + 1] = DtDumpRing(d.pairs[r], st.next[r + 1], body, &h.first[r + 1], &h.lost[r + 1], &h.torn[r + 1]);
  h.count[quest_dt::kSecClock] =
      DtDumpRing(d.clocks, st.next[quest_dt::kSecClock], body, &h.first[quest_dt::kSecClock],
                 &h.lost[quest_dt::kSecClock], &h.torn[quest_dt::kSecClock]);
  char name[96];
  std::snprintf(name, sizeof(name), "xr_dtrace_%llu_%03llu.bin", (unsigned long long)d.launch_id,
                (unsigned long long)h.dump_index);
  const std::string path = s.files_dir + "/" + name;
  uint8_t block[quest_dt::kHeaderSize] = {};
  std::memcpy(block, &h, sizeof(h));
  bool ok = false;
  if (FILE* f = std::fopen(path.c_str(), "wb")) {
    ok = std::fwrite(block, 1, sizeof(block), f) == sizeof(block) &&
         (body.empty() || std::fwrite(body.data(), 1, body.size(), f) == body.size());
    ok = std::fclose(f) == 0 && ok;
  }
  uint64_t lost = 0, torn = 0;
  for (int i = 0; i < quest_dt::kSections; ++i) {
    d.lost[i].fetch_add(h.lost[i]);
    d.torn[i].fetch_add(h.torn[i]);
    lost += h.lost[i];
    torn += h.torn[i];
  }
  d.dumps.fetch_add(1);
  d.dump_bytes.fetch_add(sizeof(block) + body.size());
  d.frames_written.fetch_add(h.count[0]);
  quest_dt::CopyName(d.last_dump, sizeof(d.last_dump), name);
  // The sync line: its logcat time against mono_ns / real_ns maps logcat (VrApi) onto CLOCK_MONOTONIC (dtrace.py).
  QLOG(ok ? ANDROID_LOG_WARN : ANDROID_LOG_ERROR,
       "XR dtrace dump %llu (%s) %s %s: mono_ns=%lld real_ns=%lld boot_ns=%lld frames %llu+%llu gate %llu rec %llu "
       "paint %llu xr %llu clock %llu lost %llu torn %llu bytes %zu source %s",
       (unsigned long long)h.dump_index, why, name, ok ? "written" : "WRITE FAILED", (long long)h.mono_ns,
       (long long)h.real_ns, (long long)h.boot_ns, (unsigned long long)h.first[0], (unsigned long long)h.count[0],
       (unsigned long long)h.count[1], (unsigned long long)h.count[2], (unsigned long long)h.count[3],
       (unsigned long long)h.count[4], (unsigned long long)h.count[5], (unsigned long long)lost,
       (unsigned long long)torn, sizeof(block) + body.size(), quest_dt::ClockSourceName(h.clock_source));
}

void DtDumpLoop() {
  pthread_setname_np(pthread_self(), "GTA4DtDump");
  setpriority(PRIO_PROCESS, 0, 19);  // (Linux: this thread) the lowest priority; the XR thread does no I/O
  DtDev& v = DtD();
  DtShared& d = DtS();
  const std::string request = S().files_dir + "/xr_dtrace_request";
  DtDumpState st;
  bool active = false;
  int64_t next_clock = 0, next_request = 0, last_dump = 0;
  while (!v.stop.load(std::memory_order_acquire)) {
    const int64_t now = DtMonoNs();
    DtRecPoll();
    if (cx412::on.load(std::memory_order_relaxed)) [[unlikely]] cx412::Poll(now,false);
    if (now >= next_clock) {
      next_clock = now + quest_dt::kSecNs;
      DtClockSample();
    }
    if (now >= next_request) {
      next_request = now + quest_dt::kSecNs;
      struct stat info;
      const bool exists = !S().files_dir.empty() && stat(request.c_str(), &info) == 0;
      if (exists && !active) {
        active = true;
        DtDump(st, "start");
        last_dump = now;
      } else if (exists) {
        bool fill = d.frames.Head() - st.next[0] >= quest_dt::kDumpFillTrigger;
        for (int r = 0; r < quest_dt::kRingCount; ++r)
          fill = fill || d.pairs[r].Head() - st.next[r + 1] >= quest_dt::kDumpFillTrigger;
        if (fill || now - last_dump >= quest_dt::kDumpPeriodNs) {
          DtDump(st, fill ? "fill" : "period");
          last_dump = now;
        }
      } else if (active) {
        active = false;
        DtDump(st, "final");
        if (cx412::on.load(std::memory_order_relaxed)) [[unlikely]] cx412::Poll(DtMonoNs(),true);
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (active) DtDump(st, "stop");
  if (cx412::on.load(std::memory_order_relaxed)) [[unlikely]] cx412::Poll(DtMonoNs(),true);
}

// The XR thread at session create (dtrace on): device PFNs, the dump thread.
void DtStart() {
  DtEnsureDev();
  cx412::Arm(Cm341Mode()==2u);
  DtDev& v = DtD();
  if (!v.dump_running) {
    v.stop.store(false, std::memory_order_release);
    v.dump_running = true;
    v.dump = std::thread(DtDumpLoop);
  }
}

// BeforeDestroyDevice, after the XR thread joined and the device is idle (the watchdog kept running through the
// idle wait, so an XR-2 waiting the injection timeline was released): threads stopped, objects destroyed.
void DtDeviceDestroyed() {
  if (!DtOn()) return;
  DtDev& v = DtD();
  v.stop.store(true, std::memory_order_release);
  if (v.dump.joinable()) v.dump.join();
  if (v.watchdog.joinable()) v.watchdog.join();
  v.dump_running = v.watchdog_running = false;
  State& s = S();
  std::lock_guard<std::mutex> lock(v.m);
  std::lock_guard<std::mutex> lock2(v.inj_m);
  if (s.device) {
    if (v.rec_pool && XrTsDev().DestroyQueryPool) XrTsDev().DestroyQueryPool(s.device, v.rec_pool, nullptr);
    if (v.inj_sem && v.DestroySemaphore) v.DestroySemaphore(s.device, v.inj_sem, nullptr);
  }
  v.rec_pool = VK_NULL_HANDLE;
  v.inj_sem = VK_NULL_HANDLE;
  if (v.table_device == s.device) {  // (the wrapped table dies with this device; a re-created one is wrapped anew)
    v.table_device = VK_NULL_HANDLE;
    v.TableResetQueryPool = nullptr;
    v.TableWriteTimestamp = nullptr;
  }
  v.inj_ready.store(false, std::memory_order_release);
  v.rec_failed = v.inj_failed = false;
  v.trip = quest_dt::InjTrip{};
  v.inj_trip.store(0, std::memory_order_release);  // (the trip latches bit 1 off for the session)
  for (DtDev::RecTs& r : v.rec) r.Reset();
  for (DtDev::Begun& b : v.begun) b = DtDev::Begun{};
  v.begun_next = 0;
  v.begun_live.store(0, std::memory_order_release);
  v.alive.store(false, std::memory_order_release);
  v.loaded = false;
  v.GetCalibrated = nullptr;
}
