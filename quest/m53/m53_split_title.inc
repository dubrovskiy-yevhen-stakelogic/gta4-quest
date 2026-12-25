// Split, the title side (logic quest/m53/m53_split.h). Included by
// glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp right after m53/m53_title.inc (uses g_sstg_t1s /
// SstgHoldOwned / SstgIsPassHash / g_sstg_* (gta4_sun_stagger.inc), SstHash / SstSlot / kSst* / g_scs_level / g_cb_on
// (gta4_sun_stagger_log.inc), g_thold_title, g_m53_arm, M53ScanFilter (m53_title.inc)).
//
//   gta4_quest_m53_split 0 | 1 | 2
//     0  off: today's path byte for byte (one relaxed load in the basis hook, the scan hook, the size cull hook,
//        TholdDecide, SstgT1After and M53OnPresent).
//     1  plan only: the main-thread planner runs on the real basis, the scan hook counts the sun scans per frame
//        parity (the order check), the render thread pairs and resolves every frame; nothing is filtered, no record
//        bit is set, the picture is today's. Line `m53-split` every 300 Presents.
//     2  live: the plan's filter reaches the sun scans (static-only on a capture frame, vehicles + peds only on a
//        dynamic frame), T-hold redraws every frame of a run with the kind in the record (Record::drive_bits
//        0x08..0x80), the recorder snapshots / restores d0 (quest/m53/m53_split_rec.inc). S1 (gta4_quest_shadow_moving)
//        and the car blob yield on the scans of a run frame (the word's run bit; they act as today outside runs).
//   gta4_quest_m53_split_oracle N      every N-th dynamic frame of a run is an oracle sandwich (A1 full redraw, B the
//                                      split frame, A2 full redraw; texture 15 compared by the recorder, m53-oracle).
//                                      0 < N < 8 is raised to 8 (a new A1 before the last sandwich's readback would
//                                      drop it: no sample ever).
//   gta4_quest_m53_split_stable_ms     the basis must be unchanged this long before a run starts (400).
//   gta4_quest_m53_split_static_ms     the static layer's age limit (2000).
//   gta4_quest_m53_split_turn_deg / _move_m   refresh triggers of the static layer (10 deg / 1 m from its capture).
//   gta4_quest_m53_split_set 0..4      the static set signature trigger (no effect while gta4_quest_m53_split is 0):
//                                      0 off (today), 1 count and log only (set=[...] in m53-split, m53-set events), 2
//                                      a capture at the next basis when the accepted static sun casters (entity +
//                                      model, count) differ from the layer's reference, 3 + the wedge mask byte, 4 +
//                                      the position (1/8 m). Mode 1 plans the same (trig set counts what mode 2 would
//                                      capture).
//   gta4_quest_m53_split_set_gap_ms    at most one set capture per this many ms (250: the flap bound).
//   at set >= 2 the draw distance scale *0x82A931BC is part of the set: a dd at the previous frame's basis or at this
//   basis other than the layer's dd (at its capture's basis) is a set difference (kind dd), and a capture whose two dd
//   samples differ is no reference (quest_m53::SplitPlanIn::dd has the proof); set 1 counts it.

REXCVAR_DEFINE_UINT32(gta4_quest_m53_split, 0, "GTA IV/Graphics/Shadows",
                      "Static / dynamic sun atlas split: 1 = plan only (planner, pairing and decision table run "
                      "and log, nothing changes), 2 = live (static layer held, vehicles / peds redrawn every frame on "
                      "the restored static layer). 0 = off (today's path).")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_oracle, 0, "GTA IV/Graphics/Shadows",
                      "Split oracle: every N-th dynamic frame of a run is planned as a sandwich (full redraw, split "
                      "frame, full redraw); the recorder compares texture 15 (line m53-oracle). 0 = off.")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_stable_ms, 400, "GTA IV/Graphics/Shadows",
                      "split: the sun basis must be unchanged this long before a run (static capture) starts.")
    .range(0, 10000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_static_ms, 2000, "GTA IV/Graphics/Shadows",
                      "split: age limit of the held static layer (a refresh capture after it).")
    .range(100, 60000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_m53_split_turn_deg, 10.0, "GTA IV/Graphics/Shadows",
                      "split: a view turn above this many degrees since the static capture refreshes it.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_m53_split_move_m, 1.0, "GTA IV/Graphics/Shadows",
                      "split: a camera move above this many metres since the static capture refreshes it.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_set, 0, "GTA IV/Graphics/Shadows",
                      "Split static set signature: 1 = count / log the accepted static sun casters per frame "
                      "against the static layer's reference (set=[...], m53-set events), 2 = also capture the static "
                      "layer at the next frame when the set (entity + model, count) changed, 3 = + the wedge mask, "
                      "4 = + the position. 0 = off. No effect while gta4_quest_m53_split is 0.")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_set_gap_ms, 250, "GTA IV/Graphics/Shadows",
                      "Split static set trigger: at most one set capture per this many milliseconds (flap bound; "
                      "also how long an invalid signature / reference waits for its capture). 0 = a capture every "
                      "second frame under flap.")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(__ANDROID__)
#include "m53/m53_split.h"

namespace {
// ---- shared between the threads ----
// The plan slots: a scan word (main writes / clears, the scan hooks read) and a render word (main writes at its
// publish, only the render thread's take empties it) per producer parity, the last published run seq
// (quest_m53::SplitSlots; one word per parity let main frame M erase render frame M-1's word).
quest_m53::SplitSlots g_m53_slots;
std::atomic<uint64_t> g_m53_ack_hash{0};        // render -> main: texture 15 complete with this basis (0 none)
std::atomic<uint32_t> g_m53_rt_faults{0};       // render -> main: faults (one per incident)
std::atomic<bool> g_m53_rt_invalidate{false};   // render -> main: the static layer was lost
std::atomic<uint32_t> g_m53_rt_flags{0};        // render -> main: kM53Flag*
constexpr uint32_t kM53FlagEvery = 1, kM53FlagNeg = 2, kM53FlagRecUnable = 4, kM53FlagTripped = 8;
// the recorder reported a trip once: latched for the process (a renderer object rebuild resets the recorder's state,
// not this)
std::atomic<bool> g_m53_tripped_ever{false};
// latched parameters (Present thread -> main)
std::atomic<uint32_t> g_m53_p_oracle{0}, g_m53_p_stable_ms{400}, g_m53_p_static_ms{2000};
std::atomic<float> g_m53_p_turn{10.0f}, g_m53_p_move{1.0f};
std::atomic<uint32_t> g_m53_p_set_level{0}, g_m53_p_set_gap_ms{250};
// scan side counters (any thread)
std::atomic<uint64_t> g_m53_sc_tests{0}, g_m53_sc_filtered{0}, g_m53_sc_drops{0};
// the static set signature: the scans add per producer parity, the basis hook of the next main frame takes the sums
// (quest_m53::SetSlots)
quest_m53::SetSlots g_m53_set;
std::atomic<uint32_t> g_m53_set_events{0};  // m53-set event lines this window (at most 8; the Present thread resets)
std::atomic<uint32_t> g_m53_a1_events{0};   // m53-a1 lines this window (at most 16; the Present thread resets)
// every mode change the Present thread latched: the basis restarts on a mode OR generation change, so a blip 2 -> 0
// -> 2 shorter than the basis gap is a restart too (quest_m53::ModeEdge)
std::atomic<uint32_t> g_m53_mode_gen{0};

// The set trigger's window counters (main thread; copied into the Present thread's stats under the lock and reset)
struct M53SetWindow {
  uint64_t cmp = 0, sig_frames = 0, cand_sum = 0, acc_sum = 0, chg = 0, chg_mask = 0, chg_pos = 0, f2f = 0, trig = 0,
           gap_wait = 0, cancel = 0, invalid = 0, dd_chg = 0;
  // run frames whose dd samples differ from the layer's dd (or capture frames whose two samples differ; the dd rule),
  // 0 -> L edges of the set level marked late; the sun phase's LOD multiplier phase+2276 at the last basis and its
  // changes between two basis calls (log only)
  uint64_t chg_dd = 0, edge = 0, lod_mul_chg = 0;
  float lod_mul = 0;
  // takes invalidated by a scan in flight across the basis (busy) / by a late flag (the rest of such a scan, a scan
  // that saw the flip, a restart), restarts of the slots (mode switch / basis gap);
  uint64_t late_busy = 0, late_flag = 0, restart = 0;
  uint32_t dn_max = 0;
  float dd = 0;
  void Add(const M53SetWindow& o) {
    cmp += o.cmp, sig_frames += o.sig_frames, cand_sum += o.cand_sum, acc_sum += o.acc_sum, chg += o.chg;
    chg_mask += o.chg_mask, chg_pos += o.chg_pos, f2f += o.f2f, trig += o.trig, gap_wait += o.gap_wait;
    cancel += o.cancel, invalid += o.invalid, dd_chg += o.dd_chg;
    chg_dd += o.chg_dd, edge += o.edge, lod_mul_chg += o.lod_mul_chg;
    late_busy += o.late_busy, late_flag += o.late_flag, restart += o.restart;
    dn_max = std::max(dn_max, o.dn_max);
    dd = o.dd;
    lod_mul = o.lod_mul;
  }
};

// ---- the main thread (the basis hook) ----
struct M53SplitMain {
  quest_m53::SplitPlanner planner;
  uint32_t seq = 0, faults_seen = 0;
  bool faults_have = false;
  uint32_t mode = 0;
  quest_m53::ModeEdge medge;  // the restart rule: mode or generation change
  bool have_p = false;
  uint32_t last_p = 0;
  uint64_t order_frames = 0, order_scans_before = 0, order_race = 0, s1_yield = 0, repeats = 0, untaken = 0;
  M53SetWindow setw;
  bool have_dd = false, have_lm = false;
  float last_dd = 0, last_lm = 0;
  uint64_t gen_restart_w = 0;  // mode blip restarts since the last copy into the stats (every set level)
};
M53SplitMain g_m53_main;
std::mutex g_m53_split_mutex;  // the copy of the main stats the Present thread logs
struct M53SplitMainStats {
  std::array<uint64_t, quest_m53::kSrCount> refused{};
  std::array<uint64_t, quest_m53::kStCount> triggers{};
  uint64_t frames = 0, captures = 0, dynamics = 0, all_in_run = 0, run_frames = 0, runs = 0, faults = 0, oracles = 0;
  double age_sum = 0, age_max = 0;
  uint64_t age_n = 0;
  uint64_t order_frames = 0, order_scans_before = 0, order_race = 0, s1_yield = 0, repeats = 0, untaken = 0;
  bool fused = false;
  uint32_t set_level = 0;
  M53SetWindow setw;  // (window: accumulated by the main thread, reset by the Present thread's print)
  uint64_t gen_restart = 0;  // (window, every set level: mode blip restarts)
} g_m53_main_stats;

// ---- the render / Present thread ----
struct M53SplitRt {
  uint32_t mode = 0;
  bool have_prev_seq = false;
  uint32_t prev_seq = 0;
  bool prev_run = false;      // the last taken word was a run word
  bool static_valid = false;  // the render thread executed a capture of static_id with static_hash
  uint64_t static_hash = 0;
  uint32_t static_id = 0;
  bool lost = false;          // a fault was reported for the current incident (one fault per incident)
  bool prev_kept = false;     // the previous executed kind kept texture 15 (capture / abort)
  bool fb_have = false;
  uint8_t fb_byte = 0;
  quest_m53::RecFb fb;
  // this decision
  bool cur_on = false, cur_filtered = false;
  quest_m53::PlanWord cur_w;
  quest_m53::ResolveOut cur;
  // window counters
  uint64_t frames = 0, decisions = 0, fb_faults = 0, kinds_sent = 0;
  std::array<uint64_t, quest_m53::kPairCount> pair{};
  std::array<uint64_t, quest_m53::kRowCount> rows{};
  uint32_t log_countdown = 300, latch_countdown = 0;
  uint64_t window = 0;
} g_m53_rt;

void M53SplitRtFault() {
  auto& rt = g_m53_rt;
  if (!rt.lost) g_m53_rt_faults.fetch_add(1, std::memory_order_relaxed);
  rt.lost = true;
  rt.static_valid = false;
  g_m53_rt_invalidate.store(true, std::memory_order_relaxed);
}

// The turn trigger's source: the viewport sub_82273280 got in r3 (phase+1184, copied on the main thread just before
// the call; sub_82270FB0 builds the caster plane sets A / B from its rows +64..+127 and tangents +716 / +712).
// Checked against the apex the call wrote (kSstCamera, from the same matrix's row 3).
constexpr uint32_t kM53ViewRows = 64, kM53ViewPos = 112, kM53ViewTanX = 716, kM53ViewTanY = 712;
constexpr float kM53ApexTol = 1e-3f;
// the phase from that viewport (r3 = phase+1184) and the phase's LOD multiplier (lfs f0,2276(r31) in sub_821DFFE8,
// G5:68646; log only, set=[... lod_mul:])
constexpr uint32_t kM53PhaseFromView = 1184, kM53PhaseLodMul = 2276;
struct M53View {
  quest_m53::ViewRays rays;
  bool ok = false;
  float apex_err = -1;  // |row3 - kSstCamera| (max component; -1: not measured)
};
M53View M53ReadView(uint8_t* base, uint32_t view, uint32_t lr, const std::array<float, 3>& cam_pos) {
  M53View v;
  if (!view || lr != kSstBasisLr) return v;
  float rows[12];
  for (uint32_t i = 0; i < 12; ++i) rows[i] = SstF(base, view + kM53ViewRows + 4 * i);
  v.rays = quest_m53::ViewRaysFrom(rows, SstF(base, view + kM53ViewTanX), SstF(base, view + kM53ViewTanY));
  const std::array<float, 3> pos = SstVec3(base, view + kM53ViewPos);
  if (!v.rays.valid || !SstFinite3(pos) || !SstFinite3(cam_pos)) return v;
  float e = 0;
  for (uint32_t k = 0; k < 3; ++k) e = std::max(e, std::fabs(pos[k] - cam_pos[k]));
  v.apex_err = e;
  v.ok = e <= kM53ApexTol;
  return v;
}

// Mode 1 only, the diagnosis of the old source (kCurrentViewportGlobal's view axis read here on the main thread: the
// render thread re-points that global on every viewport command of the draw lists it executes).
std::array<float, 3> M53ViewForwardOld(uint8_t* base, uint32_t viewport, bool& ok) {
  std::array<float, 16> vi{};
  ok = false;
  if (!viewport || !LoadFiniteGuestFloats(base, viewport + kViewportViewInverseOffset, vi)) return {};
  ok = true;
  return {vi[8], vi[9], vi[10]};  // row-major view inverse: row 2 is the view axis (as the recorder's block)
}
// the view window counters (main writes, the Present thread prints and resets; a lost max at the reset is harmless)
std::atomic<float> g_m53_v_deg_max{0}, g_m53_v_move_max{0}, g_m53_v_apex_max{0}, g_m53_o_deg_max{0};
std::atomic<uint32_t> g_m53_v_noview{0}, g_m53_o_turn{0}, g_m53_o_vp_changes{0}, g_m53_o_vp_null{0};
void M53AtomicMax(std::atomic<float>& a, float v) {
  float cur = a.load(std::memory_order_relaxed);
  while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
  }
}
struct M53OldDiag {
  bool have_vp = false, fwd_ok = false;
  uint32_t last_vp = 0;
  std::array<float, 3> static_fwd{};
};
M53OldDiag g_m53_old;

// The basis hook (main thread, after SstgBasis; only while the sun stagger mode is on). p: the producer index at the
// call's entry (SstgBasis' slot); view: r3 at the call's entry (the camera viewport); lr: the call's return address.
void M53SplitAtBasis(uint8_t* base, uint32_t p, uint32_t view, uint32_t lr) {
  using namespace quest_m53;
  auto& m = g_m53_main;
  const uint32_t mode = g_m53_split.load(std::memory_order_relaxed);
  const uint32_t pp = p & 1u;
  // one publish per producer index flip (a second call in the same main frame would publish after filtered scans)
  if (m.have_p && p == m.last_p) [[unlikely]] {
    ++m.repeats;
    return;
  }
  m.have_p = true;
  m.last_p = p;
  const int64_t now_ns = TholdTitleNowNs();
  // the static set signature of main frame M-1 and this frame's counting level (stored before the publish below: a
  // scan that reads this frame's word sees the level). A scan of M-1 still in flight makes the take invalid (busy /
  // late, quest_m53::SetSlots); a mode switch, a mode blip the Present thread latched (the generation) or a basis
  // gap (split / stagger off for a while) invalidates both parities' next takes; so does the set level's 0 -> L edge
  // (inside TakeAt)
  const uint32_t set_level = g_m53_p_set_level.load(std::memory_order_relaxed);
  const uint64_t set_interrupts = g_m53_set.interrupts, set_edges = g_m53_set.edges;
  const bool restart = m.medge.Restart(mode, g_m53_mode_gen.load(std::memory_order_seq_cst));
  const bool gen_restart = restart && mode == m.mode;  // (a blip: the mode itself is the same as at the last basis)
  const SetSig set_sig = g_m53_set.TakeAt(pp, set_level, now_ns, restart);
  // the next main frame's scan side starts empty (its scans count from 0); render words are not touched
  g_m53_slots.MainBegin(pp);
  const uint32_t scans_before = g_m53_slots.scans[pp].load(std::memory_order_seq_cst);
  // the watchdog: main frame M-2's run word in this parity was never taken (the render thread stopped deciding, e.g.
  // gta4_quest_thold switched off at run time, or it lags two main frames): refuse + fault
  const bool untaken = g_m53_slots.Untaken(pp);
  // render -> main: faults since the last call (each ends the run; 3 in 600 frames fuse)
  const uint32_t faults = g_m53_rt_faults.load(std::memory_order_relaxed);
  if (m.faults_have)
    for (uint32_t i = faults - m.faults_seen; i && i < 64; --i) m.planner.Fault();
  m.faults_have = true;
  m.faults_seen = faults;
  if (restart) {  // a switch or a blip: start over (no run, layer or reference carried across)
    m.mode = mode;
    m.planner = SplitPlanner{};
    m.faults_seen = faults;
    g_m53_old = M53OldDiag{};
  }
  // parameters (after a switch's new planner: in earlier versions they were set on the old one, and the first frame of
  // a new mode planned with the defaults)
  {
    const uint32_t n = g_m53_p_oracle.load(std::memory_order_relaxed);
    m.planner.p.oracle_n = n && n < 8 ? 8u : n;
  }
  m.planner.p.stable_ns = int64_t(g_m53_p_stable_ms.load(std::memory_order_relaxed)) * 1000000;
  m.planner.p.static_max_ns = int64_t(g_m53_p_static_ms.load(std::memory_order_relaxed)) * 1000000;
  m.planner.p.turn_deg = g_m53_p_turn.load(std::memory_order_relaxed);
  m.planner.p.move_m = g_m53_p_move.load(std::memory_order_relaxed);
  // inputs
  const uint32_t slot = SstSlot(p);
  SplitPlanIn in;
  in.now_ns = now_ns;
  in.basis_hash = SstHash(base, slot + kSstgHashOff, kSstgHashLen);
  in.ack_hash = g_m53_ack_hash.load(std::memory_order_relaxed);
  in.invalidate = g_m53_rt_invalidate.exchange(false, std::memory_order_relaxed);
  in.cam_pos = SstVec3(base, kSstCamera);
  const M53View mv = M53ReadView(base, view, lr, in.cam_pos);
  in.view = mv.rays;
  in.cam_valid = mv.ok;  // false: refused kSrNoView (no run starts, a run ends)
  if (!mv.ok) g_m53_v_noview.fetch_add(1, std::memory_order_relaxed);
  if (mv.apex_err >= 0) M53AtomicMax(g_m53_v_apex_max, mv.apex_err);
  const uint32_t flags = g_m53_rt_flags.load(std::memory_order_relaxed);
  const float range = SstF(base, slot + 20);
  uint8_t r = kSrNone;
  if (g_sstg_refused.load(std::memory_order_relaxed)) r = kSrSstgOff;
  else if (g_m53_arm.load(std::memory_order_relaxed)) r = kSrArm;
  else if (g_quest_size_stats.load(std::memory_order_relaxed) || g_quest_shadow_stats.load(std::memory_order_relaxed))
    r = kSrStats;  // (their scan-hook path is skipped by the split branch)
  else if (flags & kM53FlagEvery) r = kSrEvery;
  else if (flags & kM53FlagNeg) r = kSrTholdNeg;
  else if (flags & kM53FlagTripped) r = kSrTripped;
  else if (mode == 2 && (flags & kM53FlagRecUnable)) r = kSrRecUnable;  // (mode 1 plans as if the recorder could)
  else if (!SstgHoldOwned()) r = kSrNotOwned;
  else if (!(range >= 1.0f)) r = kSrNight;
  else if (SstgIsPassHash(in.basis_hash)) r = kSrPassHash;
  else if (scans_before) r = kSrScanFirst;
  if (untaken) [[unlikely]] {
    if (!r) r = kSrUntaken;
    ++m.untaken;
    m.planner.Fault();
  }
  in.refusal = r;
  in.set = set_sig;
  // the draw distance scale *0x82A931BC at this basis (the set trigger's dd rule; where the global is written in the
  // main frame and why two samples cover the frame's scans: quest_m53::SplitPlanIn::dd)
  const float dd = SstF(base, kDistanceScaleInputGlobal);
  in.dd = dd;
  m.planner.p.set_level = set_level;
  m.planner.p.set_gap_ns = int64_t(g_m53_p_set_gap_ms.load(std::memory_order_relaxed)) * 1000000;
  const PlanOut o = m.planner.Plan(in);
  if (o.turn_deg >= 0) M53AtomicMax(g_m53_v_deg_max, o.turn_deg);
  if (o.move_m >= 0) M53AtomicMax(g_m53_v_move_max, o.move_m);
  if (set_level) {
    // the set trigger's window counters; dd = the draw distance scale global the LOD ranges are scaled with
    // (phase+2340 = phase+2276 x *0x82A931BC): its changes answer the "dynamic draw distance moves the LOD" hypothesis
    // (now a trigger)
    auto& sw = m.setw;
    if (m.have_dd && !(dd == m.last_dd)) ++sw.dd_chg;
    m.have_dd = true;
    m.last_dd = dd;
    sw.dd = dd;
    // the sun phase's own LOD multiplier phase+2276 (phase = the basis call's viewport r3 - 1184; sub_821DFFE8:
    // phase+2340 = phase+2276 x dd), log only: the set trigger compares dd, not this factor (recomputed every frame by
    // sub_8222D6A0 from phase / viewport / manager factors and the fov; docs 8.6d "not verified"). Its changes at an
    // equal dd would move the LOD ranges as a dd step does
    if (view && lr == kSstBasisLr) {
      const float lm = SstF(base, view - kM53PhaseFromView + kM53PhaseLodMul);
      if (m.have_lm && !(lm == m.last_lm)) ++sw.lod_mul_chg;
      m.have_lm = true;
      m.last_lm = lm;
      sw.lod_mul = lm;
    }
    if (o.set_cmp) {
      ++sw.cmp;
      if (o.set_chg != kSetChgInvalid) {
        ++sw.sig_frames;
        sw.cand_sum += o.set_cand;
        sw.acc_sum += o.set_n;
        const uint32_t dn = o.set_n > o.set_n_ref ? o.set_n - o.set_n_ref : o.set_n_ref - o.set_n;
        sw.dn_max = std::max(sw.dn_max, dn);
      }
    }
    sw.chg += o.set_chg == kSetChgSet;
    sw.chg_mask += o.set_mask;  // (whatever dd does: the kind names only the first difference)
    sw.chg_pos += o.set_pos;
    sw.f2f += o.set_f2f;
    sw.trig += o.trig == kStSet;
    sw.gap_wait += o.set_gap_wait;
    sw.cancel += o.set_cancel;
    sw.invalid += o.set_invalid;
    sw.late_busy += set_sig.torn == kSetTornBusy;
    sw.late_flag += set_sig.torn == kSetTornLate;
    sw.restart += g_m53_set.interrupts != set_interrupts;
    sw.chg_dd += o.set_dd;
    sw.edge += g_m53_set.edges != set_edges;
    // (a capture-frame event -- cmp=0 -- prints the capture's own signature as both n; dd_prev = the planner's sample
    // at the previous basis, tracked at every level; dd_only=1: held by the dd bound, not set_gap_ms)
    if (o.set_chg != kSetChgNone && g_m53_set_events.fetch_add(1, std::memory_order_relaxed) < 8)
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                          "m53-set chg kind=%s n=%u->%u cand=%u age_ms=%.0f dd=%.3f lvl=%u trig=%s gap_wait=%d "
                          "cancel=%d dd_ref=%.3f dd_prev=%.3f dd_diff=%d cmp=%d dd_only=%d",
                          kSetChgNames[o.set_chg], o.set_n_ref, o.set_n, o.set_cand, double(o.set_age_ms), double(dd),
                          set_level, o.trig >= 0 ? kSplitTrigNames[size_t(o.trig)] : "-", int(o.set_gap_wait),
                          int(o.set_cancel), double(o.set_dd_ref), double(o.set_dd_prev), int(o.set_dd),
                          int(o.set_cmp), int(o.set_dd_only));
  }
  // a mode blip restart, counted at every set level (in earlier versions only inside set=[...]); it also counts a
  // plain mode switch the basis sees generation-first (the old mode with the new generation)
  m.gen_restart_w += gen_restart;
  // one line per planned oracle A1 (docs 8.6d: classes every oracle FAIL as "dd differs" / "dd equal"): the layer's dd
  // (dd at its capture's basis; amb=1: its next basis differed), dd at this A1's basis, the layer's age; the FAIL line
  // of the recorder follows 2-3 frames later (join by time: one sandwich at a time). At most 16 per window
  if (o.w.role == kRoleA1 && g_m53_a1_events.fetch_add(1, std::memory_order_relaxed) < 16)
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "m53-a1 oracles=%llu lvl=%u layer_dd=%.3f amb=%d dd=%.3f age_ms=%.0f layer=%u",
                        static_cast<unsigned long long>(m.planner.oracles), set_level, double(o.layer_dd),
                        int(o.layer_dd_amb), double(dd), double(o.layer_age_ms), unsigned(o.w.id));
  if (mode == 1) {
    // the old source, diagnosis only (not an input): would its turn trigger fire on this run frame?
    auto& od = g_m53_old;
    const uint32_t vp = LoadU32(base, kCurrentViewportGlobal);
    if (!vp) g_m53_o_vp_null.fetch_add(1, std::memory_order_relaxed);
    if (od.have_vp && vp != od.last_vp) g_m53_o_vp_changes.fetch_add(1, std::memory_order_relaxed);
    od.have_vp = true;
    od.last_vp = vp;
    bool ok = false;
    const std::array<float, 3> fwd = M53ViewForwardOld(base, vp, ok);
    if (o.w.filter == Filter::kStaticOnly) {  // a capture: the old reference
      od.fwd_ok = ok;
      od.static_fwd = fwd;
    } else if (o.turn_deg >= 0 && ok && od.fwd_ok) {
      const float d = SplitAngleDeg(fwd, od.static_fwd);
      M53AtomicMax(g_m53_o_deg_max, d);
      if (d > m.planner.p.turn_deg) g_m53_o_turn.fetch_add(1, std::memory_order_relaxed);
    }
  }
  PlanWord w = o.w;
  w.seq = ++m.seq;
  ++m.order_frames;
  if (scans_before) ++m.order_scans_before;
  if (w.run && g_scs_level.load(std::memory_order_relaxed)) ++m.s1_yield;
  // publish: hash, then the word, then re-read the scan count (seq_cst on both sides: either the scans see the word or
  // this sees their count)
  g_m53_slots.Publish(pp, PackPlan(w), in.basis_hash, w.run, w.seq);
  if (!scans_before && g_m53_slots.scans[pp].load(std::memory_order_seq_cst) != 0 && w.run) [[unlikely]] {
    // a scan raced the publish: the frame may be half filtered -- the render thread aborts it (texture 15 kept)
    g_m53_slots.MarkAbort(pp, kPlanAbortBit);
    ++m.order_race;
    ++m.planner.refused[kSrScanRace];
    m.planner.Fault();
  }
  // the Present thread's copy (one uncontended lock per main frame while the split is on)
  std::lock_guard lock(g_m53_split_mutex);
  auto& s = g_m53_main_stats;
  const auto& q = m.planner;
  s.refused = q.refused;
  s.triggers = q.triggers;
  s.frames = q.frames;
  s.captures = q.captures;
  s.dynamics = q.dynamics;
  s.all_in_run = q.all_in_run;
  s.run_frames = q.run_frames;
  s.runs = q.runs;
  s.faults = q.faults;
  s.oracles = q.oracles;
  s.age_sum = q.static_age_sum_ms;
  s.age_max = q.static_age_max_ms;
  s.age_n = q.static_age_n;
  s.order_frames = m.order_frames;
  s.order_scans_before = m.order_scans_before;
  s.order_race = m.order_race;
  s.s1_yield = m.s1_yield;
  s.repeats = m.repeats;
  s.untaken = m.untaken;
  s.fused = q.fused();
  s.set_level = set_level;
  s.gen_restart += m.gen_restart_w;
  m.gen_restart_w = 0;
  if (set_level) {
    s.setw.Add(m.setw);
    m.setw = M53SetWindow{};
  }
}

// The sun scan (sub_821D6DD0's hook, any thread) while the split is on: counts the scan for its parity (the order
// check); in mode 2 with a filtered word it runs the scan with the filter; with the set signature on (this frame's
// level, stored at its basis) it runs the scan itself on every sun scan to see the title's verdict of the static
// candidates (true: done, the caller returns). Not while the size / shadow statistics are on (their path in the hook
// needs the call; the planner refuses `stats` then anyway).
bool M53SplitScan(PPCContext& ctx, uint8_t* base, uint32_t mode) {
  const uint32_t entity = ctx.r3.u32, phase = ctx.r4.u32;
  if (!entity || !phase || LoadU32(base, phase) != quest_m53::kSunPhaseVtable) return false;
  // the set signature: a counting scan announces itself BEFORE it reads the producer parity and leaves after its last
  // term, so the take at the next basis sees a scan in flight (quest_m53::SetSlots). Set 0: one relaxed load of the
  // gate, then the parity read as before.
  bool entered = false;
  const uint32_t pp = g_m53_set.ScanEnter([base] { return LoadU32(base, kSstProducerIndex); }, entered);
  g_m53_slots.scans[pp].fetch_add(1, std::memory_order_seq_cst);
  const uint64_t word = g_m53_slots.scan_word[pp].load(std::memory_order_seq_cst);
  g_m53_sc_tests.fetch_add(1, std::memory_order_relaxed);
  quest_m53::SetAcc* acc = nullptr;
  if (entered && !g_quest_size_stats.load(std::memory_order_relaxed) &&
      !g_quest_shadow_stats.load(std::memory_order_relaxed)) [[unlikely]]
    acc = g_m53_set.Slot(entered, pp);
  const quest_m53::Filter f = mode == 2 && word ? quest_m53::UnpackPlan(word).filter : quest_m53::Filter::kAll;
  if (f == quest_m53::Filter::kAll && !acc) {
    g_m53_set.ScanLeave(entered);
    return false;
  }
  if (f != quest_m53::Filter::kAll) g_m53_sc_filtered.fetch_add(1, std::memory_order_relaxed);
  if (M53ScanFilter(ctx, base, f, acc)) g_m53_sc_drops.fetch_add(1, std::memory_order_relaxed);
  g_m53_set.ScanLeave(entered);
  return true;
}

// The size cull (sub_82271DE0, any thread): S1 / the car blob act on this caster? In mode 2 they yield on the scans of
// a run frame (the run's atlas is redrawn every frame: nothing is held, nothing to hide or to stand in for).
bool M53SplitS1Ok(uint8_t* base) {
  if (g_m53_split.load(std::memory_order_relaxed) != 2) [[likely]] return true;
  const uint32_t pp = LoadU32(base, kSstProducerIndex) & 1u;
  const uint64_t word = g_m53_slots.scan_word[pp].load(std::memory_order_relaxed);
  return !(word && quest_m53::UnpackPlan(word).run);
}

// TholdDecide (render / Present thread), after SstgT1Before and before quest_thold::Decide: take this render frame's
// plan word (consumer parity), pair it, resolve the row; mode 2 forces the redraw (in.sst_redraw). Returns non-zero
// when M53SplitApply / M53SplitAfter must run.
uint8_t M53SplitDecide(quest_thold::DecideIn& in, bool late) {
  using namespace quest_m53;
  auto& rt = g_m53_rt;
  rt.cur_on = false;
  uint8_t* base = g_sstg_base.load(std::memory_order_relaxed);
  if (!base || !t_m28_present_thread) return 0;
  rt.mode = g_m53_split.load(std::memory_order_relaxed);
  // The word is peeked BEFORE the producer index is read and emptied only if unchanged (with the old order a
  // main-thread flip + publish between the two lines handed this render frame the next word of its parity). p == c, or
  // a word that changed under the take: read, not taken -- it stays for its own render frame (verdict peqc).
  const uint32_t c = LoadU32(base, kSstConsumerIndex) & 1u;
  const uint64_t peeked = g_m53_slots.RenderPeek(c);
  bool p_eq_c = (LoadU32(base, kSstProducerIndex) & 1u) == c;
  const uint64_t word = g_m53_slots.RenderTakePeeked(c, peeked, &p_eq_c);
  const uint64_t slot_hash = g_m53_slots.hash[c].load(std::memory_order_seq_cst);
  const PlanWord w = UnpackPlan(word);
  const SstgT1State& s = g_sstg_t1s;
  const bool sstg = g_sstg_mode.load(std::memory_order_relaxed) != 0;
  const bool dvalid = sstg && s.decided_valid;
  const Pair pair = PairOf(word == 0, p_eq_c, dvalid, s.decided_pass, slot_hash, s.decided, rt.have_prev_seq,
                           rt.prev_seq, w.seq);
  // may an unknown frame be filtered: sequence bookkeeping (the last taken word was a run word, or a run word was
  // published after it), not a time window
  const bool inflight = MaybeFilteredWhenEmpty(g_m53_slots.pub_run_seq.load(std::memory_order_seq_cst),
                                               rt.have_prev_seq, rt.prev_seq, rt.prev_run);
  // (a proven pass word -- the planner's own pass_hash refusal -- ends a run as an ok word does: run_end, no fault)
  const bool run_ended = RunEnded(rt.prev_run, word != 0, pair, w.run);
  if (word && !p_eq_c) {
    rt.prev_seq = w.seq;
    rt.have_prev_seq = true;
    rt.prev_run = w.run;
  }
  ResolveIn ri;
  ri.mode = uint8_t(rt.mode);
  ri.pair = pair;
  ri.w = w;
  ri.inflight_filtered = inflight;
  ri.run_ended = run_ended;
  ri.owned = in.owned;
  ri.late = late;
  ri.neg = in.neg != 0;
  ri.same = dvalid && s.have_drawn && s.decided == s.drawn;
  ri.static_ok = rt.static_valid && rt.static_id == w.id && dvalid && rt.static_hash == s.decided;
  // mode 1 plans as if the recorder could execute every kind (the feedback is printed apart)
  ri.static_acked = rt.mode == 1 ? ri.static_ok : rt.fb.snap_valid && rt.fb.snap_id == w.id;
  ri.rec_able = rt.mode == 1 || (rt.fb.able && !rt.fb.tripped);
  ri.prev_kept = rt.prev_kept;
  rt.cur = Resolve(ri);
  rt.cur_w = w;
  rt.cur_filtered = w.filter != Filter::kAll;
  rt.cur_on = true;
  ++rt.pair[pair];
  ++rt.decisions;
  if (rt.mode == 2 && rt.cur.sst_redraw) in.sst_redraw = true;
  return 1;
}

// After quest_thold::Decide (the record is final except these bits): the kind / tag bits on a plain redraw record
// (mode 2), the render thread's static layer and fault bookkeeping (both modes: mode 1 simulates).
void M53SplitApply(quest_thold::Decision& d) {
  using namespace quest_m53;
  auto& rt = g_m53_rt;
  if (!rt.cur_on) return;
  ResolveOut& o = rt.cur;
  const bool flags_plain = !(d.rec.flags & (quest_thold::kFlagInverted | quest_thold::kFlagNoDrop));
  bool redraw_plain = d.rec.verdict == uint8_t(quest_thold::Verdict::kRedraw) && flags_plain;
  // Mode 1 does not force the redraw (in.sst_redraw is mode 2 only), so it simulates it: a row that asks for the
  // redraw counts a plain hold as the plain redraw mode 2 would have made of it (quest_thold::Decide: sst_redraw drops
  // the kept map, so a hold becomes a redraw; night / no data stay).
  if (quest_m53::Mode1CountsHoldAsRedraw(rt.mode, o.sst_redraw, d.rec.verdict == uint8_t(quest_thold::Verdict::kHold),
                                         flags_plain))
    redraw_plain = true;
  ApplyVerdict(o, redraw_plain, rt.cur_filtered);
  if (!redraw_plain) o.tag = false;
  ++rt.rows[o.row];
  if (rt.mode == 2 && (o.kind != SplitKind::kNone || o.tag)) {
    d.rec.drive_bits = uint8_t(d.rec.drive_bits | PackBits(o.kind, rt.cur_w.id, o.tag));
    ++rt.kinds_sent;
  }
  if (o.fault) M53SplitRtFault();
  if (o.static_lost) rt.static_valid = false;
  if (o.kind == SplitKind::kCapture) {
    rt.static_valid = true;
    rt.static_hash = g_sstg_t1s.decided;
    rt.static_id = rt.cur_w.id;
    rt.lost = false;  // a new layer: the next incident reports again
  }
  rt.prev_kept = o.kind == SplitKind::kCapture || o.kind == SplitKind::kAbort;
}

// SstgT1After's redraw branch (mode 2): true = the "after" of the row was applied (SstgT1After returns); false =
// today's bookkeeping (drawn = decided).
bool M53SplitT1After(bool& have_drawn) {
  const auto& rt = g_m53_rt;
  if (!rt.cur_on || rt.mode != 2) return false;
  switch (rt.cur.after) {
    case quest_m53::kAfterKeep:
    case quest_m53::kAfterCapture: return true;  // texture 15 was not redrawn with this basis: drawn untouched
    case quest_m53::kAfterForget: have_drawn = false; return true;
    default: return false;
  }
}

// After SstgT1After: the ack for the planner (texture 15 complete with this basis), the decision consumed.
void M53SplitAfter() {
  const SstgT1State& s = g_sstg_t1s;
  g_m53_ack_hash.store(s.have_drawn && g_sstg_mode.load(std::memory_order_relaxed) ? s.drawn : 0u,
                       std::memory_order_relaxed);
  g_m53_rt.cur_on = false;
}

// TholdOnPresent, after a successful feedback query: the recorder's byte (Feedback::drive_pad).
void M53SplitNoteFeedback(uint8_t byte) {
  using namespace quest_m53;
  auto& rt = g_m53_rt;
  const RecFb f = UnpackFb(byte);
  if (rt.fb_have) {
    const uint32_t delta = FaultDelta(rt.fb.faults, f.faults);
    if (delta) {
      rt.fb_faults += delta;
      M53SplitRtFault();
    }
    // the snapshot the render thread relies on is gone
    if (rt.fb.snap_valid && !f.snap_valid && rt.static_valid) M53SplitRtFault();
  }
  rt.fb_have = true;
  rt.fb_byte = byte;
  rt.fb = f;
  if (f.tripped) g_m53_tripped_ever.store(true, std::memory_order_relaxed);
}

// M53OnPresent (every Present): latch, flags, the line.
void M53SplitOnPresent() {
  using namespace quest_m53;
  auto& rt = g_m53_rt;
  if (rt.latch_countdown == 0) {
    rt.latch_countdown = 8;
    const uint32_t mode = REXCVAR_GET(gta4_quest_m53_split);
    const uint32_t was = g_m53_split.load(std::memory_order_relaxed);
    if (mode != was) {
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53-split: mode=%u (0 off, 1 plan only, 2 live)", mode);
      // (before the mode store: a basis that sees the new generation with the old mode only restarts once more)
      g_m53_mode_gen.fetch_add(1, std::memory_order_seq_cst);
      rt.static_valid = false;
      rt.prev_kept = false;
      rt.lost = false;
      rt.prev_run = false;
      if (was == 2) {
        // the off edge of the live split: the plan words go, and T-hold's next owned decisions redraw (the stagger's
        // off-edge counter: the kept atlas may be a capture / dynamic one)
        for (uint32_t i = 0; i < 2; ++i) {
          g_m53_slots.scan_word[i].store(0, std::memory_order_seq_cst);
          g_m53_slots.render_word[i].store(0, std::memory_order_seq_cst);
        }
        if (g_sstg_off_redraws.load(std::memory_order_relaxed) < kSstgOffRedraws)
          g_sstg_off_redraws.store(kSstgOffRedraws, std::memory_order_relaxed);
      }
    }
    g_m53_split.store(mode <= 2 ? mode : 0u, std::memory_order_relaxed);
    g_m53_p_oracle.store(REXCVAR_GET(gta4_quest_m53_split_oracle), std::memory_order_relaxed);
    g_m53_p_stable_ms.store(REXCVAR_GET(gta4_quest_m53_split_stable_ms), std::memory_order_relaxed);
    g_m53_p_static_ms.store(REXCVAR_GET(gta4_quest_m53_split_static_ms), std::memory_order_relaxed);
    g_m53_p_turn.store(float(REXCVAR_GET(gta4_quest_m53_split_turn_deg)), std::memory_order_relaxed);
    g_m53_p_move.store(float(REXCVAR_GET(gta4_quest_m53_split_move_m)), std::memory_order_relaxed);
    {
      const uint32_t lvl = REXCVAR_GET(gta4_quest_m53_split_set);
      if (lvl != g_m53_p_set_level.load(std::memory_order_relaxed))
        __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                            "m53-split: set=%u (0 off, 1 count only, 2 trigger set, 3 + mask, 4 + position)", lvl);
      g_m53_p_set_level.store(lvl <= 4 ? lvl : 0u, std::memory_order_relaxed);
      g_m53_p_set_gap_ms.store(std::min<uint32_t>(REXCVAR_GET(gta4_quest_m53_split_set_gap_ms), 1000u),
                               std::memory_order_relaxed);
    }
  }
  --rt.latch_countdown;
  const uint32_t mode = g_m53_split.load(std::memory_order_relaxed);
  if (!mode) [[likely]] return;
  // render -> main flags: SUN SHADOWS EVERY FRAME / not adaptive (gta4_quest_shadow_update 0 -> m12_on 0), a T-hold /
  // stagger negative control or the spread dry run, the recorder's state
  const auto& t = g_thold_title;
  uint32_t flags = 0;
  if (!t.fb_ok || !t.fb.m12_on || !t.fb.adaptive) flags |= kM53FlagEvery;
  if ((t.fb_ok && t.fb.neg) || g_sstg_negctl.load(std::memory_order_relaxed) ||
      g_ssp_mode.load(std::memory_order_relaxed))
    flags |= kM53FlagNeg;
  if (!rt.fb.able) flags |= kM53FlagRecUnable;
  if (rt.fb.tripped || g_m53_tripped_ever.load(std::memory_order_relaxed)) flags |= kM53FlagTripped;
  g_m53_rt_flags.store(flags, std::memory_order_relaxed);
  ++rt.frames;
  if (--rt.log_countdown) return;
  rt.log_countdown = 300;
  M53SplitMainStats ms;
  {
    std::lock_guard lock(g_m53_split_mutex);
    ms = g_m53_main_stats;
    g_m53_main_stats.setw = M53SetWindow{};  // (the set group is per window)
    g_m53_main_stats.gen_restart = 0;
  }
  // (main = the planner since the mode was set; pair / res / fb / scan = this 300-Present window)
  std::string line = fmt::format("w={} mode={} main frames={} runs={} run_frames={} "
                                 "kinds=[cap:{} dyn:{} all_in_run:{}] oracles={} trig=[",
                                 ++rt.window, mode, ms.frames, ms.runs, ms.run_frames, ms.captures, ms.dynamics,
                                 ms.all_in_run, ms.oracles);
  for (uint32_t i = 0; i < kStCount; ++i) line += fmt::format("{}{}:{}", i ? " " : "", kSplitTrigNames[i], ms.triggers[i]);
  line += "] ref=[";
  for (uint32_t i = 1; i < kSrCount; ++i) line += fmt::format("{}{}:{}", i > 1 ? " " : "", kSplitRefNames[i], ms.refused[i]);
  line += "] pair=[";
  for (uint32_t i = 0; i < kPairCount; ++i) line += fmt::format("{}{}:{}", i ? " " : "", kPairNames[i], rt.pair[i]);
  line += "] res=[";
  for (uint32_t i = 0; i < kRowCount; ++i) line += fmt::format("{}{}:{}", i ? " " : "", kRowNames[i], rt.rows[i]);
  line += fmt::format("] fb=[faults:{} id:{} valid:{} tripped:{} able:{}] kinds_sent={} decisions={} planner_faults={} "
                      "fused={} static_age_ms=avg:{:.0f},max:{:.0f} order=[frames:{} scans_before_basis:{} race:{}] "
                      "scan=[sun:{} filtered:{} drops:{}] s1_yield={} basis_repeats={} untaken={}",
                      rt.fb_faults, rt.fb.snap_id, int(rt.fb.snap_valid), int(rt.fb.tripped), int(rt.fb.able),
                      rt.kinds_sent, rt.decisions, ms.faults, int(ms.fused), ms.age_n ? ms.age_sum / double(ms.age_n) : 0.0,
                      ms.age_max, ms.order_frames, ms.order_scans_before, ms.order_race,
                      g_m53_sc_tests.exchange(0, std::memory_order_relaxed),
                      g_m53_sc_filtered.exchange(0, std::memory_order_relaxed),
                      g_m53_sc_drops.exchange(0, std::memory_order_relaxed), ms.s1_yield, ms.repeats, ms.untaken);
  // the turn source (appended at the end: older parsers keep working): this window's max turn / move measured on
  // run frames against the capture, frames with an unreadable view (refused noview), max |row3 - apex|
  line += fmt::format(" view=[deg_max:{:.2f} move_max_m:{:.3f} noview:{} apex_err_max:{:.4f}]",
                      g_m53_v_deg_max.exchange(0, std::memory_order_relaxed),
                      g_m53_v_move_max.exchange(0, std::memory_order_relaxed),
                      g_m53_v_noview.exchange(0, std::memory_order_relaxed),
                      g_m53_v_apex_max.exchange(0, std::memory_order_relaxed));
  // mode 1: the old source's diagnosis (run frames whose kCurrentViewportGlobal axis is > turn_deg from that axis at
  // the capture, its max angle, how often the global changed between two basis calls, how often it was 0)
  if (mode == 1)
    line += fmt::format(" old=[turn:{} deg_max:{:.1f} vp_changes:{} vp_null:{}]",
                        g_m53_o_turn.exchange(0, std::memory_order_relaxed),
                        g_m53_o_deg_max.exchange(0, std::memory_order_relaxed),
                        g_m53_o_vp_changes.exchange(0, std::memory_order_relaxed),
                        g_m53_o_vp_null.exchange(0, std::memory_order_relaxed));
  // gen_restart = restarts on a mode blip (every set level since the dd, also a plain switch the basis saw
  // generation-first), a1 = m53-a1 lines this window (the oracle's A1 frames, at most 16 printed)
  line += fmt::format(" gen_restart={} a1={}", ms.gen_restart, g_m53_a1_events.exchange(0, std::memory_order_relaxed));
  // the static set signature (gta4_quest_m53_split_set != 0), appended at the end: cand/f / acc/f = static candidates /
  // accepted per compared run frame, chg = run frames whose set (entity + model, count) differs from the layer's
  // reference, chg_mask / chg_pos = the set equal, the mask / position differs (counted whatever dd does since the dd),
  // f2f = frames whose set differs from the previous frame's (flap), trig = set captures, gap_wait = changes held by
  // set_gap_ms (dd alone: by the dd bound), cancel = oracle sandwiches cancelled, invalid = signatures not comparable,
  // dn_max = max |n - n_ref|,
  // dd = *0x82A931BC at the last basis, dd_chg = its changes between two basis calls; late_busy = takes made invalid
  // by a sun scan still in flight across the basis (the B1 precondition, expected 0), late_flag = takes made invalid
  // by a late flag (the next takes after a late_busy, after a restart), restart = slot restarts (mode switch / basis
  // gap > 250 ms); appended: chg_dd = run frames whose dd samples differ from the layer's dd (also under a set change;
  // only against a dd reference made at level != 0) and capture frames whose two dd samples differ (the dd rule; a set
  // capture at level >= 2), edge = set level 0 -> L edges that marked the takes late, gen_restart = the same window
  // value as above (kept for the parsers); lod_mul = the sun phase's phase+2276 at the last basis, lod_mul_chg = its
  // changes between two basis calls (log only, docs 8.6d)
  if (ms.set_level) {
    const auto& sw = ms.setw;
    const double k = sw.sig_frames ? 1.0 / double(sw.sig_frames) : 0.0;
    line += fmt::format(" set=[lvl:{} cand/f:{:.0f} acc/f:{:.0f} chg:{} chg_mask:{} chg_pos:{} f2f:{} trig:{} gap_wait:{} "
                        "cancel:{} invalid:{} dn_max:{} dd:{:.3f} dd_chg:{} cmp:{} events:{} late_busy:{} late_flag:{} "
                        "restart:{} chg_dd:{} edge:{} gen_restart:{} lod_mul:{:.4f} lod_mul_chg:{}]",
                        ms.set_level, double(sw.cand_sum) * k, double(sw.acc_sum) * k, sw.chg, sw.chg_mask, sw.chg_pos,
                        sw.f2f, sw.trig, sw.gap_wait, sw.cancel, sw.invalid, sw.dn_max, sw.dd, sw.dd_chg, sw.cmp,
                        g_m53_set_events.exchange(0, std::memory_order_relaxed), sw.late_busy, sw.late_flag,
                        sw.restart, sw.chg_dd, sw.edge, ms.gen_restart, sw.lod_mul, sw.lod_mul_chg);
  }
  QuestLogLong("m53-split ", line);
  rt.pair = {};
  rt.rows = {};
  rt.fb_faults = rt.kinds_sent = rt.decisions = rt.frames = 0;
}
}  // namespace (the functions above are declared in gta4_native_hooks.cpp's anonymous namespace, next to SstgT1Before)
#endif  // __ANDROID__
