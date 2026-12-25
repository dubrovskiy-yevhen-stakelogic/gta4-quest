// "lane foundation": cvars, latches, counters and the GTA4LANE log line. Included by graphics_system.cpp inside
// rex::graphics::gta4_native, at the end of the quest include list (before lane_lifetime.inc, lane_facts.inc,
// lane_writer.inc, lane_census.inc). The std-only types are quest/lane/lane_types.h (included with the other quest
// headers at the top).
//
// M1 changes no picture and no draw stream. Bits of gta4_quest_lane (uint32, default 2 since earlier -- the lifetime
// protocol C-1 LIVE / S1 need, NdpLiveFrameReason kLfLane; 0 before --, hot reload; latched per
// frame: the render worker at each Present for the next assembly frame, the recorder at each RecordNativeFrame, the
// producer at each lean producer frame):
//   1  census only (lane_census.inc): every lean record's LaneClass (members / heads from the real A-full writer's
//      placement), old-path draws by exclusion reason, nd_masks breaks a lane would cause, recorder-served members.
//      M2-0 (lane_m20.inc, log only): M2's would-be tails (admission gates 1-9, a simulated coverage table), their
//      outcome on the recorder (served / late by cause, P4a bind per member, head exits), a 1/64 timed LaneMem build:
//      a third line "lane m20" (the input of quest/tools/m47/lane_summary.py).
//   2  recorder_done lifetime protocol (lane_lifetime.inc): slot reopen, LRU / X eviction and the producer reset
//      wait for min(worker_done, recorder_done); on check frames a released slot's records are poisoned (0xA5).
//      Bit 2 alone adds no per-record worker work (the record hooks run only for bits 1 / 4 / 8: g_lane_w_rec).
//   4  intern-keyed worker facts live (lane_facts.inc): NdAfWorkerWrite's run-key target / core / ref of a lean
//      expansion come from a memo keyed by the record's (targets, fixed, material) intern ids instead of the
//      NdAfLiteMemo over the command; check frames recompute the old way and compare (NdFactsSame) BEFORE serving:
//      a mismatch serves the old memo's hashes ("fallback"), so a check frame's decisions are never the lane's
//      wrong ones. Not served while F1 (gta4_quest_m46 bit 1) runs.
//   8  record-keyed A-full writer in the shadow (lane_writer.inc): the writer's decision and window bytes repeated
//      from the record alone and compared with the real writer's (writes nothing).
//   16 / 32 reserved for M2 (member lane) / M3 (non-member lane): no effect in M1.
// gta4_quest_lane_check N (odd; an even N is made odd, 0 = never): every N-th worker frame is a check frame.
// gta4_quest_lane_nc 1: on check frames two rotating negative controls; never set in fps runs.
//   comparator controls ("ncc"): a copy of the derived result with one field flipped must compare different (the
//     spec's "core ^= 1 as R11": proves the comparator only);
//   input controls ("nci"): the lane's own computation rerun from one perturbed INPUT -- facts: a stride, the
//     declaration hash, an RT format, a fixed-state field or the primitive; writer: the record's VS bank shifted by
//     one register (bytes) or a stride (link) -- must come out bad. A perturbation that leaves the result unchanged
//     (e.g. a shifted bank with equal registers) is counted "vac" (vacuous), not injected.
//
// Logcat GTA4LANE every ~5 s while gta4_quest_lane is not 0 (two lines, each < 1 KB; with bit 1 a third, "lane m20",
// documented in lane_m20.inc):
//   lane b=<bits> chk=<N> nc=<0|1> frames=<n> rec_pf=<lean records> old_pf=<old draws>
//     cls[mem,head,nonmem,up,notlean,temporal,light,trace,plan,topo,atlas,refl,dyntex,volatile,diag,foreign]=<pf,..>
//     share m2/m3/m4=<% of draws> breaks_pf= head_late_pf= rskip_pf=<members the recorder served per frame>
//     drop_pf=<C1w-dropped records> span_pf=<records the spans carried> xfail=<failed expansions>
//     sum_ok=<1: lean records + failed expansions = span records, classes = records + old draws>
//   lane2 memo mat <hit>/<miss> core <hit>/<miss> clr=<mat>/<core clears> ev=<mat>/<core evictions>
//     served=<n> unused=<n> guard=<n> fallback=<n> fx_chk/bad=<n>/<n> rfx_chk/bad=<n>/<n>
//     w_cmp/bad=<n>/<n> w_chk=<n> bad[link,head,off,q,bytes]=<n,..> w_skip=<n> ncc inj/caught=<n>/<n>
//     nci inj/caught/vac=<n>/<n>/<n> skip=<lean frames not released> skip_would=<n> slot_hw=<n> slot_hw_w=<n>
//     poison=<n> hook_span_ns/rec(1/64)=<ns> w_bytes_ns/chk=<ns> rec_done= wk_done=
//   hook_span_ns: LaneWorkerExpanded's start to LaneWorkerWritten's end of a sampled record (1 of 64, not on check
//   frames) -- it INCLUDES C1wFilter and the real NdAfWorkerWriteLean in between: a hooks-cost upper bound, not
//   the lane's own cost (the QCPU kWNdHooks bucket carries that: every lane record hook runs inside it).
//   slot_hw / slot_hw_w: maxima since the producer's latch last changed (bits / check), not per line.
// A verdict is the reader's: fx_bad = rfx_bad = w_bad = 0, ncc caught = injected > 0 and nci caught = injected > 0
// on a check lap (quest/tools/m47/lane_summary.py prints one per run).

REXCVAR_DEFINE_UINT32(gta4_quest_lane, 2, "GTA IV/Graphics/Native Renderer",
                      "M1 lane foundation (bits, picture and draw stream unchanged): 1 census, 2 recorder_done "
                      "lifetime protocol, 4 intern-keyed worker facts live, 8 shadow record-keyed A-full writer "
                      "(compare only), 16 / 32 reserved (M2 / M3, no effect). GTA4LANE lines every 5 s. "
                      "Default 2 (C-1 LIVE / S1, "
                      "gta4_quest_c 33796, need exactly bit 2)")
    .range(0, quest_lane::kBitsKnown)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (decided explicitly): kept at 7 with lane 2. With bit 2 every 7th producer frame memsets the released arena slot with
// 0xA5 (lane_lifetime.inc LaneProducerSlotOpen): a late reader (C-1 LIVE's recorder reads records) draws garbage
// visibly, never a plausible stale record. The promotion rule said check 0; that configuration is not measured.
// s1_default_check.py pins 7.
REXCVAR_DEFINE_UINT32(gta4_quest_lane_check, 7, "GTA IV/Graphics/Native Renderer",
                      "M1 lane check period N (odd; even values are made odd; 0 never): every N-th worker frame "
                      "recomputes the lane facts the old way and compares, hashes the shadow writer's window bytes; "
                      "with bit 2 every N-th producer frame poisons a released arena slot")
    .range(0, 1023)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lane_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "M1 lane negative controls (never in fps runs): 1 = on check frames a comparator control (a "
                      "copy with one field flipped) and an input control (the lane's computation rerun from one "
                      "perturbed input) must both come out bad")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kLaneWindowNs = 5000000000ull;
constexpr uint32_t kLaneSampleMask = 63;  // hook_span_ns: 1 of 64 records timed
constexpr uint32_t kLaneBytesEvery = 16;   // check frames: 1 of 16 placements has its window bytes compared

// ---- render worker (single thread: plain fields) ----
uint32_t g_lane_w = 0;          // latched bits (0: every worker hook returns at once)
bool g_lane_w_rec = false;      // bits 1 / 4 / 8 latched: the per-record hooks run (bit 2 alone needs none)
uint32_t g_lane_w_check_n = 0;  // latched period
bool g_lane_w_check = false;    // this assembly frame is a check frame
bool g_lane_w_nc = false;       // negative control latched (check frames only)
uint32_t g_lane_w_ucp = 0;      // gta4_quest_ucp_canon at the latch (LaneCtxWord)
uint32_t g_lane_w_epoch = 0;    // bumped when the latch inputs moved (LaneCtxWord)
uint64_t g_lane_w_frame = 0;    // worker frames (Presents) seen while on
uint32_t g_lane_w_nc_rot = 0;   // rotating comparator control (facts)
uint32_t g_lane_w_nci_rot = 0;  // rotating input control (facts)
uint64_t g_lane_w_window_ns = 0;
uint64_t g_lane_w_window_frames = 0;

struct LaneWorkerCounts {
  uint64_t mat_hit = 0, mat_miss = 0, core_hit = 0, core_miss = 0;
  uint64_t served = 0, unused = 0;  // bit 4: hashes served from the lane / a lean draw the lite path did not ask for
  uint64_t fallback = 0;              // bit 4 check frames: a mismatch, the old memo served instead
  uint64_t fx_chk = 0, fx_bad = 0;    // bit 4 check: lane facts vs NdFactsOf (old way), before serving
  uint64_t rfx_chk = 0, rfx_bad = 0;  // bit 8 check: facts built from the record alone vs NdFactsOf
  uint64_t w_cmp = 0, w_bad = 0, w_chk = 0, w_skip = 0;
  std::array<uint64_t, 5> w_bad_bits{};  // link, head, off, q, bytes
  uint64_t nc_inj = 0, nc_caught = 0;               // comparator controls (facts + writer)
  uint64_t nci_inj = 0, nci_caught = 0, nci_vac = 0;  // input controls (facts + writer)
  uint64_t hook_ns = 0, hook_samples = 0, records = 0;
  uint64_t w_bytes_ns = 0;  // the window-bytes work (readback + expected) of the compared samples (w_chk)
};
LaneWorkerCounts g_lane_wc;
uint32_t g_lane_w_bad_logs = 0;  // first mismatches logged (session)
uint64_t g_lane_w_t0 = 0;        // the sampled record's start (0: not sampled)

// ---- recorder (single writer, read by the worker's log) ----
std::atomic<uint64_t> g_lane_r_skip{0};  // NdAfHeadSkip: members served by their head (bit 1)

// ---- producer (single writer, read by the worker's log) ----
std::atomic<uint64_t> g_lane_p_skip{0};        // lean frames not opened because the slot was not released
std::atomic<uint64_t> g_lane_p_skip_would{0};  // ... that only the recorder's cursor held (what bit 2 costs)
std::atomic<uint32_t> g_lane_p_slot_hw{0};     // most slots in use at an open, readers = the gate used (since
                                               // the producer latch last changed: reset there by its only writer)
std::atomic<uint32_t> g_lane_p_slot_hw_w{0};   // ... readers = the worker only (today's gate)
std::atomic<uint64_t> g_lane_p_poison{0};      // released slots poisoned on check frames (bit 2)

inline void LaneBump(std::atomic<uint64_t>& c, uint64_t n = 1) {
  c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);  // single writer
}
inline void LaneMax(std::atomic<uint32_t>& c, uint32_t v) {
  if (v > c.load(std::memory_order_relaxed)) c.store(v, std::memory_order_relaxed);  // single writer
}
inline void LaneLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, "GTA4LANE", line.c_str());
#else
  REXLOG_INFO("GTA4LANE {}", line);
#endif
}
inline uint32_t LaneCheckPeriod() {
  const uint32_t n = REXCVAR_GET(gta4_quest_lane_check);
  return n ? (n | 1u) : 0u;
}
}  // namespace
