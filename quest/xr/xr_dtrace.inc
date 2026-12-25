// The delivery trace, part 1 - the rings, the launch props and the pair-event hooks every thread calls. Included by
// quest_xr.cpp inside namespace quest_xr { namespace { right before xr_m29.inc (whose stamps feed it). Pure logic:
// xr_dtrace_logic.h. Device parts: xr_dtrace_dev.inc (after xr_ts.inc); the XR thread: xr_dtrace_presenter.inc; the
// recorder's exports: xr_dtrace_exports.inc. debug.gta4.xr_dtrace unset / not "1": g_dt_on stays false, every hook is
// one acquire load (callers test it first), DtS() is never built, nothing is logged (an explicit non-"1" value logs
// one "off" line).

std::atomic<bool> g_dt_on{false};  // latched at InitializeXr (DtReadLaunch); never set again
// (acquire: a hook that sees true also sees g_dt and the DtShared that DtReadLaunch built before the release store)
inline bool DtOn() { return g_dt_on.load(std::memory_order_acquire); }

struct DtShared {
  quest_dt::SeqRing<quest_dt::FrameRec, quest_dt::kFrameRing> frames;
  quest_dt::SeqRing<quest_dt::PairEv, quest_dt::kPairRing> pairs[quest_dt::kRingCount];
  quest_dt::SeqRing<quest_dt::ClockRec, quest_dt::kClockRing> clocks;
  int64_t start_mono = 0;  // DtReadLaunch
  uint64_t launch_id = 0;  // CLOCK_REALTIME seconds of the start (the dump files' <launch>)
  uint32_t inject_launch = 0, pulse_launch = 0;  // the props at launch (the header; the XR thread re-reads them at 1 Hz)
  // queues (ADD 6): the VkQueue of XR-1 (EndGuestCopy) and of the recorder's frame submit (DtRecSubmit)
  std::atomic<uint64_t> xr1_queue{0}, rec_queue{0};
  std::atomic<bool> queues_logged{false};
  char prio[24] = "?";      // the layout (CreateVulkanDevice)
  char calib[64] = "?";     // the calibrateable time domains (xr_dtrace_dev.inc)
  std::atomic<bool> calib_enabled{false};
  // the GPU tick -> CLOCK_MONOTONIC mapping in use (dump thread, 1 Hz): mono = ticks * period + offset
  std::atomic<int64_t> offset_ns{0};
  std::atomic<int32_t> source{quest_dt::kClkNone};
  // leaf; held only by the dump thread's 1 Hz copy (DtClockSample) and a noter's Note; every noter (XR-1 GPU under
  // ring_mutex, XR-2 collect, recorder query reads) try_locks it: a miss drops that one observation (minf_miss)
  std::mutex minf_mutex;
  quest_dt::MinFilter minf;
  std::atomic<uint64_t> minf_miss{0};
  // counters for the 5 s line
  std::atomic<uint64_t> dumps{0}, dump_bytes{0}, frames_written{0};
  std::atomic<uint64_t> lost[quest_dt::kSections]{}, torn[quest_dt::kSections]{};
  std::atomic<uint64_t> rec_ts_ok{0}, rec_ts_skipped{0};
  // D0 crash fix: recorder frames whose stamps were refused (quest_dt::RecArm, not kArmBusy), the newest reason, and
  // the reasons already logged (one line per kind)
  std::atomic<uint64_t> rec_ts_refused{0};
  std::atomic<uint32_t> rec_ts_refused_why{0}, rec_ts_refused_logged{0};
  std::atomic<uint64_t> inj_requests{0}, inj_gpu{0}, inj_host{0}, inj_fail{0};
  std::atomic<uint64_t> inj_claim_miss{0};  // recorder submits that found inj_m busy (the watchdog's): no claim then
  char last_dump[96] = "";
};
DtShared* g_dt = nullptr;  // built once by DtReadLaunch when on; never freed (threads may outlive the presenter)
inline DtShared& DtS() { return *g_dt; }

// Ring of a stamp (stamp index: 0 cam, 1 title, 2 present -> gate; 3 tag -> rec; 4 xr1 -> paint; 5 gpu -> xr).
inline int DtStampRing(int stamp) {
  return stamp <= 2 ? quest_dt::kRingGate : stamp == 3 ? quest_dt::kRingRec : stamp == 4 ? quest_dt::kRingPaint
                                                                                         : quest_dt::kRingXr;
}
inline void DtPair(int ring, const quest_dt::PairEv& e) { DtS().pairs[ring].Write(e); }
inline quest_dt::PairEv DtEv(uint32_t serial, uint16_t kind, int64_t t, uint16_t aux = 0) {
  quest_dt::PairEv e;
  e.serial = serial;
  e.kind = kind;
  e.t = t;
  e.aux = aux;
  return e;
}
// A stamp (the very time took: ADD 2, no second clock).
inline void DtStamp(uint32_t serial, int stamp, int64_t t) {
  DtPair(DtStampRing(stamp), DtEv(serial, quest_dt::kEvStamp, t, uint16_t(stamp)));
}
// M29Publish (XR thread, head_mutex held): the publication record.
inline void DtPublish(uint32_t serial, int64_t t_locate, int64_t t_wait, int64_t pdt_pub, int64_t target) {
  quest_dt::PairEv e = DtEv(serial, quest_dt::kEvPublish, t_locate);
  e.a = uint64_t(t_wait);
  e.b = uint64_t(pdt_pub);
  e.c = uint64_t(target);
  DtPair(quest_dt::kRingXr, e);
}
// PaceGate (gate thread, pace mutex held): a release.
inline void DtGate(uint32_t serial, int64_t begin, int64_t end, int who, int action, bool waited, bool woke) {
  quest_dt::PairEv e = DtEv(serial, quest_dt::kEvGate, end,
                            uint16_t((action & 0xff) | (waited ? 0x100 : 0) | (woke ? 0x200 : 0)));
  e.a = uint64_t(begin);
  e.b = uint64_t(who);
  DtPair(quest_dt::kRingGate, e);
}

// The recorder thread's last tag (TagGuestImage -> DtRecFrameBegin in the same refresh callback).
thread_local uint32_t t_dt_tag_serial = 0;
thread_local uint64_t t_dt_tag_seq = 0;
inline void DtTagged(uint32_t serial, uint64_t sequence) {
  t_dt_tag_serial = serial;
  t_dt_tag_seq = sequence;
}

// InitializeXr (before M29Extensions: dtrace forces the stamps on). Returns true when on.
bool DtReadLaunch() {
  char on[PROP_VALUE_MAX] = {}, inj[PROP_VALUE_MAX] = {}, pulse[PROP_VALUE_MAX] = {};
  const bool set = __system_property_get("debug.gta4.xr_dtrace", on) > 0;
  const bool inj_set = __system_property_get("debug.gta4.xr_dt_inject", inj) > 0;
  __system_property_get("debug.gta4.xr_dt_pulse", pulse);
  if (!quest_dt::ParseOn(on)) {
    if (set) QLOG(ANDROID_LOG_WARN, "XR dtrace off (debug.gta4.xr_dtrace '%s')", on);
    uint32_t unknown = 0;
    if (inj_set && quest_dt::ParseInject(inj, &unknown))
      QLOG(ANDROID_LOG_ERROR, "XR dtrace inject refused: %s (debug.gta4.xr_dt_inject '%s')",
           quest_dt::InjRefuseName(quest_dt::kInjNoDtrace), inj);
    return false;
  }
  if (!g_dt) g_dt = new DtShared();
  DtShared& d = DtS();
  timespec mono{}, real{};
  clock_gettime(CLOCK_MONOTONIC, &mono);
  clock_gettime(CLOCK_REALTIME, &real);
  d.start_mono = int64_t(mono.tv_sec) * quest_dt::kSecNs + mono.tv_nsec;
  d.launch_id = uint64_t(real.tv_sec);
  d.inject_launch = quest_dt::ParseInject(inj);
  d.pulse_launch = quest_dt::ParsePulse(pulse) ? 1u : 0u;
  g_dt_on.store(true, std::memory_order_release);
  QLOG(ANDROID_LOG_WARN,
       "XR dtrace 1: rings frames %u + pairs %d x %u (gate rec paint xr) + clock %u; dump every %lld s "
       "(early at %u new records) while <files>/xr_dtrace_request exists -> xr_dtrace_%llu_<n>.bin; m29 stamps "
       "forced on; inject '%s' pulse '%s' (bits run only with xr_dtrace 1, re-read at 1 Hz)",
       quest_dt::kFrameRing, quest_dt::kRingCount, quest_dt::kPairRing, quest_dt::kClockRing,
       (long long)(quest_dt::kDumpPeriodNs / quest_dt::kSecNs), quest_dt::kDumpFillTrigger,
       (unsigned long long)d.launch_id, inj, pulse);
  return true;
}
