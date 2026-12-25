// M53X exact split, the title side, OBSERVATION ONLY (logic quest/m53/m53_exact.h). Included by
// glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp right after m53/m53_split_title.inc (uses RageGuestMem,
// LoadU32 / LoadU8, GuestPointer, QuestLogLong, g_thold_title, SstgHoldOwned, kSstSlotBase / kSstSlotStride /
// kSstConsumerIndex, g_m53_split, g_m53_arm, g_t3_armed, g_hiz_cull, g_rage_shadow_mode, g_sdc_mode).
//
//   gta4_quest_m53x 0 | 1 | 2
//     0  off (default): one relaxed load in the executor hook (TH), the cascade begin / end hooks, the static command
//        hook and the resource release hook; one relaxed fetch_add on every Present (the Present count) and the
//        cvar read on every 8th.
//     1  observe: nothing is skipped, nothing is written to the guest, the recorder / T-hold / the cascade counters
//        are not touched; the picture is today's. On the render thread: the pre-walk at the first cascade begin of a
//        frame (its refusals counted by reason), the frame's static command records (from the walk, or -- when the walk
//        refuses -- collected as the commands execute: the "post" list), the planner of mode 2 simulated on them
//        (a recorder that always acks one frame later), the deep words of the simulated layer re-read every frame,
//        the dry late check at each static command (walk frames only), the view after each cascade begin, the
//        released resources against the simulated layer; line `m53x:` every 300 Presents, `m53x-trace:` for the
//        first K events (gta4_quest_m53x_trace K).
//        P1b: the window heads (the five sun shadow parameter DLCs after each begin) in the global key; the key's
//        differences by field / slot bin against the layer and the previous frame; a second simulated planner with a
//        HYPOTHESIS mask of slot bytes (no reader found on the raster path; NOT proven: quest_m53x::SlotByteRelaxed) --
//        sim_*_relaxed, a simulation only; the strict decision split by today's held / drawn frame; removed entries
//        classed (wedge empty / moved wedge / absent / partial) and followed for their return. Lines m53x-g:, m53x-r:,
//        m53x-g4: (all observe).
//     2  live: NOT BUILT; runs as 1 (logged once).
//   gta4_quest_m53x_trace K: the first K events (a row-4 frame of the simulated planner, or a deep change of the
//     simulated layer) are printed, each with up to kM53xTraceLines entries (model, wedge, old / new quaternion and
//     position, distance, bucket, flags, drawable chain, the first different deep word old / new).
//   gta4_quest_m53x_trace_every W: at most one tracer event (and one m53x-g4 line of each kind) per W windows.

REXCVAR_DEFINE_UINT32(gta4_quest_m53x, 0, "GTA IV/Graphics/Shadows",
                      "M53X exact static / dynamic sun atlas split: 1 = observe (walk, records, simulated planner, dry "
                      "late check, line m53x; nothing changes), 2 = live (not built yet: runs as 1). 0 = off.")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53x_trace, 0, "GTA IV/Graphics/Shadows",
                      "M53X tracer: print the first K events (row-4 frames / deep changes), each with up to 16 "
                      "entries (m53x-trace lines). 0 = off.")
    .range(0, 10000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53x_trace_every, 0, "GTA IV/Graphics/Shadows",
                      "M53X tracer spacing: at most one tracer event (and one m53x-g4 line of each kind) per this many "
                      "300-Present windows, so the budget spans the lap instead of the first seconds. 0 = no spacing.")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(__ANDROID__)
#include <chrono>

#include "m53/m53_exact.h"

namespace {
std::atomic<uint64_t> g_m53x_present{0};  // the Present count (the frame boundary for "one segment per frame")
std::atomic<uint32_t> g_m53x_gen{0};      // mode generation
std::atomic<uint32_t> g_m53x_trace_k{0};
std::atomic<uint32_t> g_m53x_trace_every{0};
// Released guest resources (D3DResource_Release, any thread) for the render thread's probe of the layer's set.
quest_m53x::XReleaseLog g_m53x_rel;
constexpr uint32_t kM53xTraceLines = 16;  // entries printed per tracer event
// (a post record's window context is not known without the walk: an empty context, so the HYPOTHETICAL simulation of
// post frames -- "if the walk could read this frame" -- can still count them; the live mode never uses post lists)
constexpr uint8_t kM53xNoCtx[quest_m53x::kCtxBytes] = {};

// A small id per thread (0 = none yet) for the owner word.
std::atomic<uint32_t> g_m53x_next_token{1};
uint32_t M53xToken() {
  static thread_local uint32_t token = 0;
  if (!token) token = g_m53x_next_token.fetch_add(1, std::memory_order_relaxed);
  return token;
}

constexpr uint32_t kM53xGTrace = 6;  // m53x-g4 lines per mode generation and kind (out of +16..+191 only / inside)
constexpr uint32_t kM53xBins = quest_m53x::kSlotBytes / 16;

struct M53xRt {  // the render thread's state: owned by the thread that runs begin(cascade) in this mode generation
  M53xRt() { eng_rx.relaxed_global = true; }
  quest_m53x::XEngine eng;
  // P1b: the second simulation (sim_*_relaxed): the same planner with a HYPOTHESIS mask of slot bytes (no reader
  // found on the raster path, NOT proven: quest_m53x::SlotByteRelaxed). A simulation only: nothing reads it but the
  // m53x-g line, and its shares are no argument for a live rule.
  quest_m53x::XEngine eng_rx;
  quest_m53x::XFrame f;
  quest_m53x::Walk walk;  // (reused: the statics vector keeps its capacity)
  quest_m53x::XDeep deep;  // (reused)
  // owner: (mode generation << 32) | thread token; claimed by compare_exchange in M53xBeginEntry only
  std::atomic<uint64_t> own{0};
  std::atomic<uint64_t> thread_bad{0};  // hooks of a non-owner thread while the generation is owned
  bool seg_open = false;
  bool post = false;  // the walk refused: records collected as the commands execute
  uint64_t seg_present = UINT64_MAX;
  uint32_t cascade = 0;  // the open cascade window (post list wedges)
  uint32_t forced_first = 0;
  bool forced_have = false;
  uint32_t last_forced = 0;
  bool s_dirty = false;
  bool s_dirty_rx = false;  // (a release hit the relaxed simulation's layer)
  uint8_t views[quest_m53x::kMaxCasc][quest_m53x::kViewBytes] = {};
  uint32_t n_views = 0;
  uint32_t gen = 0;
  // window counters (reset at each m53x line)
  uint64_t frames = 0, refused = 0, refused_by[8] = {}, walk_by[quest_m53x::kWalkCount] = {}, post_frames = 0;
  uint64_t multi_seg = 0, end_missing = 0, late_chg = 0, view_chg = 0, forced_chg = 0, bad_reads = 0;
  uint64_t recs = 0, dyn = 0, state = 0, hold = 0, rel_overflow = 0;
  uint64_t sim_walk[size_t(quest_m53x::XKind::kCount)] = {}, sim_post[size_t(quest_m53x::XKind::kCount)] = {};
  // cost (R4): the walk + its records (thread CPU), the sum of the per-static hook work per frame (steady clock: two
  // clock reads per static are included), the planner (thread CPU); avg per frame and max
  uint64_t walk_ns = 0, walk_max_ns = 0, walk_n = 0;
  uint64_t static_ns = 0, static_max_ns = 0, static_frame_ns = 0, static_n = 0;
  uint64_t decide_ns = 0, decide_max_ns = 0, decide_n = 0;
  uint32_t unk_vt = 0, unk_exec = 0, unk_fn = 0, unk_fail = 0, unk_off = 0;  // the window's last refused DLC (reset per line)
  // P1c: the observe mode's census of every unknown DLC (per frame; the window's sum, reset per line)
  quest_m53x::UnkCensus census_frame, census_win;
  // P1d: the segment's entry state (read at the begin entry), the walked frames' tainted statics / taint DLCs
  quest_m53x::XEntry ent;
  uint64_t tainted = 0, taints = 0;
  uint64_t log_at = 300;
  uint32_t trace_left = 0;      // events left
  bool trace_event_open = false;
  uint32_t trace_lines = 0;     // entries printed in the open event
  uint64_t trace_dropped = 0;   // entries beyond kM53xTraceLines
  uint64_t win = 0;             // the window number (every line of one window carries it)
  // ---- P1b: the window heads, the global key, the removed events ----
  quest_m53x::XHead heads[quest_m53x::kMaxCasc];  // read at each begin(i) of the open segment (ReadHead)
  uint32_t heads_mask = 0;                        // cascades whose head was read and checked out
  uint64_t params = 0, head_bad = 0, head_late = 0, head_none = 0, hh_mismatch = 0, head_pflag = 0;
  // the global key against the strict layer's (gd_layer: frames with a valid layer) and against the previous frame
  uint64_t gd_frames = 0, gd_layer[quest_m53x::kGfCount] = {}, gbin_layer[kM53xBins] = {};
  uint64_t gd_prev_frames = 0, gd_prev[quest_m53x::kGfCount] = {}, gbin_prev[kM53xBins] = {};
  uint64_t out176_only = 0, in176 = 0, nonslot_only = 0, pc_same = 0, par_diff = 0, slot_moved = 0, slot_moved_bin[kM53xBins] = {};
  uint64_t views_hist[quest_m53x::kMaxCasc + 1] = {};
  quest_m53x::XGlobal g_prev;
  bool g_prev_have = false;
  uint32_t layer_cons = 0;  // the consumer index when the strict simulation last rebuilt its layer
  uint8_t slot_begin[quest_m53x::kSlotBytes] = {};  // the consumer slot at the segment's first begin
  uint32_t gtrace_out = 0, gtrace_in = 0;           // m53x-g4 budget left
  // gta4_quest_m53x_trace_every: the first window a next tracer event / m53x-g4 line may be printed in
  uint64_t trace_next_win = 0, gtrace_next_in = 0, gtrace_next_out = 0;
  // the strict decision split by today's frame (T-hold hold / drawn)
  uint64_t why_held[quest_m53x::kWhyCount] = {}, why_drawn[quest_m53x::kWhyCount] = {};
  uint64_t sim_held[size_t(quest_m53x::XKind::kCount)] = {}, sim_drawn[size_t(quest_m53x::XKind::kCount)] = {};
  // the relaxed simulation
  uint64_t sim_rx_walk[size_t(quest_m53x::XKind::kCount)] = {}, sim_rx_post[size_t(quest_m53x::XKind::kCount)] = {};
  uint64_t view_chg_rx = 0, decide_rx_ns = 0, decide_rx_max_ns = 0, diag_ns = 0, diag_max_ns = 0;
  // removed events (strict layer)
  quest_m53x::XPoseIndex pidx;
  quest_m53x::XFlicker flick;
  uint32_t frame_no = 0;
  uint64_t rm_class[quest_m53x::kRmCount] = {}, rm_held = 0, rm_drawn = 0;
  std::array<float, 3> cam_last{};
  bool cam_have = false;
  // the MAIN thread's camera (sub_82271DE0's 0x82C5D470: written for the frame it builds now, read here without a
  // sync when an older frame's segment closes) moved by this much since the previous close, mm. NOT the camera of the
  // frame whose records are compared: a hint of motion only.
  double cam_main_mm = -1.0;
};
std::atomic<M53xRt*> g_m53x_rt{nullptr};

uint64_t M53xThreadNs() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
}
uint64_t M53xSteadyNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

// Row 0's refusals: the reason index or -1.
int M53xRefusal() {
  if (g_m53_split.load(std::memory_order_relaxed)) return 0;
  if (g_m53_arm.load(std::memory_order_relaxed)) return 1;
  if (g_t3_armed.load(std::memory_order_relaxed)) return 2;
  if (g_hiz_cull.load(std::memory_order_relaxed)) return 3;
  if (g_rage_shadow_mode.load(std::memory_order_relaxed)) return 4;
  const auto& t = g_thold_title;
  if (t.fb_ok && t.fb.neg) return 5;
  if (t.state == quest_thold::FrameState::kNight) return 6;
  if (!SstgHoldOwned()) return 7;
  return -1;
}
constexpr const char* kM53xRefNames[8] = {"split", "arm", "t3", "hiz_cull", "rage_shadow", "thold_neg", "night",
                                          "not_owned"};

// The state if this thread owns the current mode generation. claim (M53xBeginEntry only): a generation nobody owns yet
// is taken by compare_exchange (the thread that runs the cascade begin). Hooks of a thread that does not own it return
// null; while another thread owns it they are counted (thread_bad).
M53xRt* M53xOwned(bool claim) {
  M53xRt* rt = g_m53x_rt.load(std::memory_order_acquire);
  if (!rt) return nullptr;
  const uint64_t gen = g_m53x_gen.load(std::memory_order_relaxed);
  const uint32_t me = M53xToken();
  uint64_t v = rt->own.load(std::memory_order_acquire);
  if ((v >> 32) != gen) {
    if (!claim) return nullptr;  // (the generation is not owned yet: nothing to observe)
    const uint64_t want = gen << 32 | me;
    if (!rt->own.compare_exchange_strong(v, want, std::memory_order_acq_rel)) v = rt->own.load(std::memory_order_acquire);
    else v = want;
  }
  if ((v >> 32) != gen) return nullptr;
  if (uint32_t(v) != me) {
    rt->thread_bad.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  return rt;
}

quest_m53x::XGlobal M53xGlobals(uint8_t* base, const quest_m53x::Walk& w) {
  quest_m53x::XGlobal g;
  const uint32_t cons = LoadU32(base, kSstConsumerIndex);
  std::memcpy(g.slot, GuestPointer(base, kSstSlotBase + (cons & 1u) * kSstSlotStride), quest_m53x::kSlotBytes);
  // d0_handle / d0_desc: not readable on the title side at the walk (the recorder's d0); 0 here (open issue O6)
  g.casc_first = w.first_cascade, g.casc_last = w.last_cascade;
  g.mode_gen = g_m53x_gen.load(std::memory_order_relaxed);
  g.sdc_mode = g_sdc_mode.load(std::memory_order_relaxed);
  // forced (0x831C2F54) is written by the 'pre' DLC inside the segment: it is checked per command instead (O5) and the
  // 'pre' DLC's argument is in every record's window context
  // P1d: the entry state (g.ent) is read at the segment's begin entry (M53xReadEntry), the caller copies it in
  return g;
}

// P1d: what the P1d context DLCs read besides their own bytes, at the segment's begin entry (quest_m53x::XEntry).
// one reader for the title and the host simulator: quest_m53x::ReadEntry (guest loads only).
void M53xReadEntry(uint8_t* base, quest_m53x::XEntry* e) { quest_m53x::ReadEntry(RageGuestMem{base}, e); }

// The executor's arena (TH ExecScope) or the main one.
uint32_t M53xArena() {
  const quest_m53x::ExecTls ex = quest_m53x::t_exec;
  return ex.valid && ex.arena ? ex.arena : quest_m53x::kArena;
}

void M53xClose(M53xRt& rt, uint8_t* base);

// The window head of begin(cascade) (P1b): the parameter DLCs at consumer page + cursor (the begin hook runs with the
// cursor already past the begin call-DLC). Observe only: the post frames' global key and the walk frames' late check.
void M53xReadHead(M53xRt& rt, uint8_t* base, int32_t cascade) {
  if (cascade < 0 || uint32_t(cascade) >= quest_m53x::kMaxCasc) return;
  const uint32_t arena = M53xArena();
  const uint32_t sel = LoadU32(base, arena + quest_m53x::kConsSel);
  quest_m53x::XHead& h = rt.heads[cascade];
  const uint32_t page = sel < 2 ? LoadU32(base, arena + sel * 4) : 0u;
  if (sel < 2 && base[arena + 8 + sel] != 0) {  // the page's end flag: the bytes at the cursor need not be DLCs (as
    h = quest_m53x::XHead{};                    // PreWalk's kWalkPageFlag)
    ++rt.head_pflag;
    return;
  }
  if (!page || quest_m53x::ReadHead(RageGuestMem{base}, page, LoadU32(base, arena + quest_m53x::kConsCur), &h) !=
                   quest_m53x::kWalkOk) {
    h = quest_m53x::XHead{};
    ++rt.head_bad;
    return;
  }
  rt.heads_mask |= 1u << cascade;
}

// sub_82272428 hook, before __imp__ (the executing begin call-DLC is at consumer page + cursor - 16).
void M53xBeginEntry(uint8_t* base, int32_t cascade) {
  M53xRt* p = M53xOwned(true);
  if (!p) return;
  M53xRt& rt = *p;
  rt.cascade = uint32_t(cascade);
  const uint64_t present = g_m53x_present.load(std::memory_order_relaxed);
  if (const uint32_t gen = g_m53x_gen.load(std::memory_order_relaxed); gen != rt.gen) {
    // a mode switch: the simulated layer, XPrev and the open segment go (the engine's tables keep their memory)
    rt.gen = gen;
    rt.seg_open = false;
    rt.eng.layer.Invalidate();
    rt.eng.have_prev = false;
    rt.eng_rx.layer.Invalidate();
    rt.eng_rx.have_prev = false;
    rt.g_prev_have = false;
    rt.cam_have = false;
    rt.flick.Reset();
    rt.trace_left = g_m53x_trace_k.load(std::memory_order_relaxed);
    rt.gtrace_out = rt.gtrace_in = rt.trace_left ? kM53xGTrace : 0u;
    rt.trace_next_win = rt.gtrace_next_in = rt.gtrace_next_out = 0;
  }
  if (rt.seg_open) {
    if (present == rt.seg_present) {  // (begin(k > 0) of the open segment)
      M53xReadHead(rt, base, cascade);
      return;
    }
    ++rt.end_missing;  // the last end never matched: closed here, at the next frame's first begin
    M53xClose(rt, base);
  }
  if (present == rt.seg_present) {
    if (cascade == 0) ++rt.multi_seg;  // a second segment starting at cascade 0 in one frame: not observed
    return;
  }
  rt.seg_present = present;
  ++rt.frames;
  if (const int r = M53xRefusal(); r >= 0) {
    ++rt.refused, ++rt.refused_by[r];
    rt.f.Reset();
    quest_m53x::PlanIn in;
    in.mode = 0;
    const auto none = [](const quest_m53x::XRec&, quest_m53x::XDeep*) { return false; };
    rt.eng.Decide(rt.f, in, quest_m53x::XGlobal{}, false, none);  // (row 0: the simulated layer goes)
    rt.eng_rx.Decide(rt.f, in, quest_m53x::XGlobal{}, false, none);
    return;
  }
  const uint64_t t0 = M53xThreadNs();
  M53xReadEntry(base, &rt.ent);  // P1d: the segment's entry state, before any DLC of the segment runs
  quest_m53x::Walk& w = rt.walk;
  const quest_m53x::ExecTls ex = quest_m53x::t_exec;
  const uint32_t arena = M53xArena();
  const uint32_t sel = LoadU32(base, arena + quest_m53x::kConsSel);
  bool ok = sel < 2;
  w.Reset();
  if (ok) {
    const uint32_t page = LoadU32(base, arena + sel * 4);
    const uint32_t cursor = LoadU32(base, arena + quest_m53x::kConsCur);
    const bool page_flag = base[arena + 8 + sel] != 0;
    const RageGuestMem mem{base};
    // P1c: the census of unknown DLCs in the observe mode only (the verdict stays unk_vt; live: no census)
    const bool census = quest_m53x::g_on.load(std::memory_order_relaxed) == 1;
    rt.census_frame.Reset();
    quest_m53x::UnkCensus* const cen = census ? &rt.census_frame : static_cast<quest_m53x::UnkCensus*>(nullptr);
    // P1e: the walk steps the inline casters by their O1 layouts (PreWalkO1) -- only when the executor's arena is the
    // one the inline readers hard-code (sub_821BB9A0 / sub_821BBDA8: 0x82B38B58); else the P1d walk (inline refused)
    if (!page || cursor < 16) {
      ok = false;
    } else if (arena == quest_m53x::kArena) {
      ok = quest_m53x::PreWalkO1(mem, page, cursor - 16, ex.valid, ex.stop, page_flag, &w, cen);
    } else {
      ok = quest_m53x::PreWalk(mem, page, cursor - 16, ex.valid, ex.stop, page_flag, &w, cen);
    }
    if (!page || cursor < 16) w.fail = quest_m53x::kWalkBadBegin;
    if (census) rt.census_win.Merge(rt.census_frame);
  } else {
    w.fail = quest_m53x::kWalkBadBegin;
  }
  ++rt.walk_by[w.fail];
  if (w.unk_vt)  // (unk_vt / inline / param_mid / param_shape: every refusal that names a DLC)
    rt.unk_vt = w.unk_vt, rt.unk_exec = w.unk_exec, rt.unk_fn = w.unk_fn, rt.unk_fail = w.fail,
    rt.unk_off = w.unk_off - (w.unk_off >= w.begin_off ? w.begin_off : 0u);  // (from the segment's begin)
  rt.f.Reset();
  rt.n_views = 0;
  rt.forced_have = false;
  rt.post = !ok;
  rt.static_frame_ns = 0;
  if (ok) {
    const RageGuestMem mem{base};
    rt.f.recs.reserve(w.statics.size());
    for (const quest_m53x::WalkCmd& c : w.statics) {
      quest_m53x::XRec r;
      quest_m53x::ReadRec(mem, c.cmd, c.wedge, &r, c.ctx);
      rt.f.recs.push_back(r);
    }
    rt.f.seg_begin_off = w.begin_off, rt.f.seg_end_off = w.end_off, rt.f.stop_id = ex.stop;
    rt.dyn += w.dyn, rt.state += w.state, rt.params += w.params;
    rt.tainted += w.tainted, rt.taints += w.taints;
  } else {
    rt.f.recs.reserve(1024);
  }
  rt.f.kind = quest_m53x::XKind::kObserve;
  rt.seg_open = true;
  // P1b: the window heads of this segment (read at each begin) and the consumer slot as the segment starts (H3)
  for (quest_m53x::XHead& h : rt.heads) h = quest_m53x::XHead{};
  rt.heads_mask = 0;
  M53xReadHead(rt, base, cascade);
  std::memcpy(rt.slot_begin, GuestPointer(base, kSstSlotBase + (LoadU32(base, kSstConsumerIndex) & 1u) * kSstSlotStride),
              quest_m53x::kSlotBytes);
  const uint64_t dt = M53xThreadNs() - t0;
  rt.walk_ns += dt, rt.walk_max_ns = std::max(rt.walk_max_ns, dt), ++rt.walk_n;
  // the released resources since the last frame against the simulated layer's set (an overflow: dirty)
  bool hit_rx = false;
  if (g_m53x_rel.Drain(rt.eng.layer.res, &rt.rel_overflow, &rt.eng_rx.layer.res, &hit_rx)) rt.s_dirty = true;
  if (hit_rx) rt.s_dirty_rx = true;
}

// sub_82272428 hook, after __imp__: the view this window's casters use.
void M53xBeginExit(uint8_t* base, int32_t cascade) {
  M53xRt* p = M53xOwned(false);
  if (!p || !p->seg_open || cascade < 0 || uint32_t(cascade) >= quest_m53x::kMaxCasc) return;
  const uint32_t view = LoadU32(base, quest_m53x::kCurrentView);
  if (!view) return;
  std::memcpy(p->views[cascade], GuestPointer(base, view + quest_m53x::kViewOff), quest_m53x::kViewBytes);
  p->n_views = std::max<uint32_t>(p->n_views, uint32_t(cascade) + 1);
}

// sub_821BB6D8 hook, before everything else of that hook: the dry late check (walk) or the post list. Never skips.
void M53xStatic(uint8_t* base, uint32_t cmd) {
  M53xRt* p = M53xOwned(false);
  if (!p || !p->seg_open) return;
  M53xRt& rt = *p;
  const uint64_t t0 = M53xSteadyNs();
  const uint32_t forced = LoadU32(base, quest_m53x::kForced);
  if (!rt.forced_have) rt.forced_first = forced, rt.forced_have = true;
  const RageGuestMem mem{base};
  if (rt.post) {
    if (rt.f.recs.size() < quest_m53x::kMaxRecs) {
      quest_m53x::XRec r;
      quest_m53x::ReadRec(mem, cmd, uint8_t(std::min<uint32_t>(rt.cascade, 255u)), &r, kM53xNoCtx);
      rt.f.recs.push_back(r);
    }
  } else {
    quest_m53x::AtStatic(rt.f, mem, cmd, forced, rt.forced_first, &rt.late_chg);
  }
  rt.static_frame_ns += M53xSteadyNs() - t0;
}

// sub_822728D8 hook, after __imp__: the segment closes at the walk's end; a post list closes where the stream's next
// DLC is not begin(cascade + 1) (the walk's rule, from the consumer's own cursor: no main-thread global).
void M53xEndExit(uint8_t* base, int32_t cascade) {
  M53xRt* p = M53xOwned(false);
  if (!p || !p->seg_open) return;
  M53xRt& rt = *p;
  const uint32_t arena = M53xArena();
  const uint32_t sel = LoadU32(base, arena + quest_m53x::kConsSel);
  const uint32_t cursor = LoadU32(base, arena + quest_m53x::kConsCur);
  if (!rt.post) {
    if (cursor != rt.f.seg_end_off) return;
  } else if (sel < 2 && cascade >= 0) {
    const uint32_t page = LoadU32(base, arena + sel * 4);
    if (page && quest_m53x::NextIsBegin(RageGuestMem{base}, page, cursor, uint32_t(cascade) + 1)) return;
  }
  M53xClose(rt, base);
}

uint32_t M53xBe32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// P1b H4: the slot words of a frame whose global key differs from the strict layer's (old > new), the first
// kM53xGTrace frames of each kind per mode generation (only with gta4_quest_m53x_trace > 0).
void M53xGTrace(M53xRt& rt, const quest_m53x::XGlobal& old, const quest_m53x::XGlobal& g,
                const quest_m53x::XGDiff& d, uint32_t cons, uint32_t prod, bool held) {
  uint32_t& left = d.in176 ? rt.gtrace_in : rt.gtrace_out;  // (out: out176_only and nonslot_only)
  uint64_t& next = d.in176 ? rt.gtrace_next_in : rt.gtrace_next_out;
  if (!left || rt.win < next) return;
  --left;
  if (const uint32_t every = g_m53x_trace_every.load(std::memory_order_relaxed)) next = rt.win + every;
  // (rt.win + 1: the number the m53x / m53x-g / m53x-r lines of the window this frame falls in will carry)
  std::string line = fmt::format("win={} present={} kind={} fields=[", rt.win + 1, rt.seg_present,
                                 d.in176 ? "in176" : d.Out176Only() ? "out176_only" : "nonslot_only");
  for (uint32_t i = 0, k = 0; i < quest_m53x::kGfCount; ++i)
    if (d.fields >> i & 1u) line += fmt::format("{}{}", k++ ? " " : "", quest_m53x::GFieldName(i));
  line += fmt::format("] first={} cons={} prod={} layer_cons={} post={} thold={} views={} words=[", d.first, cons, prod,
                      rt.layer_cons, int(rt.post), held ? "hold" : "drawn", rt.n_views);
  uint32_t k = 0;
  for (uint32_t w = 0; w < quest_m53x::kSlotBytes / 4; ++w)
    if (d.words >> w & 1u) {
      if (k < 16)
        line += fmt::format("{}+{}:{:08X}>{:08X}", k ? " " : "", 4 * w, M53xBe32(old.slot + 4 * w), M53xBe32(g.slot + 4 * w));
      ++k;
    }
  line += fmt::format("] nwords={} casc_last={}>{} heads_n=", k, old.casc_last, g.casc_last);
  for (uint32_t c = 0; c < quest_m53x::kMaxCasc; ++c) line += fmt::format("{}{}", c ? "," : "", g.head[c].n);
  QuestLogLong("m53x-g4: ", line);
}

// P1b: the global key's diagnostics (before the strict decision: its layer's key is still the one S was drawn with),
// the consumer slot's stability over the segment, the parity of the indices, the views, the camera's move.
void M53xDiag(M53xRt& rt, uint8_t* base, const quest_m53x::XGlobal& g) {
  const uint64_t t0 = M53xThreadNs();
  const uint32_t cons = LoadU32(base, kSstConsumerIndex), prod = LoadU32(base, kSstProducerIndex);
  if (((cons ^ prod) & 1u) == 0) ++rt.pc_same;
  ++rt.views_hist[std::min<uint32_t>(rt.n_views, quest_m53x::kMaxCasc)];
  for (uint32_t i = 0; i < quest_m53x::kSlotBytes; ++i)
    if (rt.slot_begin[i] != g.slot[i]) {
      ++rt.slot_moved, ++rt.slot_moved_bin[i / 16];
      break;
    }
  bool mism = false, none = false;
  for (uint32_t c = 0; c < quest_m53x::kMaxCasc; ++c) {
    const quest_m53x::XHead& h = g.head[c];
    if (c < rt.n_views && h.n == 0) none = true;
    if (h.n != quest_m53x::kHeadParams) continue;
    for (uint32_t p = 0; p < quest_m53x::kHeadParams; ++p)
      mism = mism || h.p[p].handle != LoadU32(base, quest_m53x::kParamHandleGlobals[p]);
  }
  rt.hh_mismatch += mism, rt.head_none += none;
  const bool held = g_thold_title.state == quest_thold::FrameState::kHold;
  if (rt.eng.layer.valid) {
    const quest_m53x::XGDiff d = quest_m53x::DiffGlobal(rt.eng.layer.g, g);
    ++rt.gd_frames;
    if (d.Any()) {
      for (uint32_t i = 0; i < quest_m53x::kGfCount; ++i) rt.gd_layer[i] += d.fields >> i & 1u;
      if (d.first >= 0) ++rt.gbin_layer[d.first / 16];
      if (d.in176) {
        ++rt.in176;
      } else if (d.Out176Only()) {
        ++rt.out176_only;
      } else {
        ++rt.nonslot_only;  // (the slot equal: a window head, cascade bound, mode, sdc or forced differs)
      }
      if ((cons ^ rt.layer_cons) & 1u) ++rt.par_diff;
      M53xGTrace(rt, rt.eng.layer.g, g, d, cons, prod, held);
    }
  }
  if (rt.g_prev_have) {
    const quest_m53x::XGDiff d = quest_m53x::DiffGlobal(rt.g_prev, g);
    ++rt.gd_prev_frames;
    for (uint32_t i = 0; i < quest_m53x::kGfCount; ++i) rt.gd_prev[i] += d.fields >> i & 1u;
    if (d.first >= 0) ++rt.gbin_prev[d.first / 16];
  }
  rt.g_prev = g, rt.g_prev_have = true;
  const std::array<float, 3> cam = SstVec3(base, kSstCamera);
  rt.cam_main_mm = rt.cam_have ? SstLen(SstSub(cam, rt.cam_last)) * 1000.0 : -1.0;
  rt.cam_last = cam, rt.cam_have = true;
  const uint64_t dt = M53xThreadNs() - t0;
  rt.diag_ns += dt, rt.diag_max_ns = std::max(rt.diag_max_ns, dt);
}

void M53xClose(M53xRt& rt, uint8_t* base) {
  rt.seg_open = false;
  quest_m53x::XFrame& f = rt.f;
  rt.recs += f.recs.size();
  rt.bad_reads += f.bad_reads;
  rt.static_ns += rt.static_frame_ns, rt.static_max_ns = std::max(rt.static_max_ns, rt.static_frame_ns), ++rt.static_n;
  if (rt.post) ++rt.post_frames;
  if (g_thold_title.state == quest_thold::FrameState::kHold) ++rt.hold;
  if (rt.forced_have && rt.forced_first != rt.last_forced) ++rt.forced_chg;
  rt.last_forced = rt.forced_first;
  const bool held = g_thold_title.state == quest_thold::FrameState::kHold;  // today's path holds this frame's atlas
  quest_m53x::PlanIn in;
  in.mode = 1;
  in.deep_verify = true;
  // (the walk's refusal is counted apart; the simulated planner runs on the records -- a post frame is the
  // HYPOTHETICAL "if the walk could read it": its shares are printed apart, sim_post)
  in.walk = quest_m53x::kWalkOk;
  quest_m53x::XGlobal g = [&] {
    quest_m53x::Walk w;
    w.first_cascade = 0, w.last_cascade = rt.n_views ? rt.n_views - 1 : 0;
    return M53xGlobals(base, w);
  }();
  g.ent = rt.ent;  // P1d: read at the begin entry (M53xReadEntry)
  // P1b: the window heads into the key -- the walk's (what the live mode would plan with) on walk frames, checked
  // against the ones read at each begin (head_late); the per-begin reads on post frames
  if (!rt.post) {
    quest_m53x::HeadsInto(rt.walk, &g);
    for (uint32_t c = 0; c < quest_m53x::kMaxCasc; ++c)
      if ((rt.heads_mask >> c & 1u) && std::memcmp(&rt.heads[c], &rt.walk.head[c], sizeof(quest_m53x::XHead)) != 0) {
        ++rt.head_late;
        break;
      }
  } else {
    for (uint32_t c = 0; c < quest_m53x::kMaxCasc; ++c) g.head[c] = rt.heads[c];
    for (uint32_t c = 0; c < quest_m53x::kMaxCasc; ++c) rt.params += rt.heads[c].n;
  }
  M53xDiag(rt, base, g);
  const RageGuestMem mem{base};
  const uint32_t forced = rt.forced_first;
  auto deep = [&](const quest_m53x::XRec& r, quest_m53x::XDeep* d) {
    quest_m53x::ReadDeep(mem, r, forced, d);
    return d->DeepOk();
  };
  rt.trace_event_open = false, rt.trace_lines = 0;
  rt.pidx.built = false;
  auto trace = [&](const quest_m53x::XTraceEv& ev) {
    // P1b: every removed entry is classed (wedge empty / moved to another wedge / absent), split by today's frame,
    // and followed for its return (XFlicker)
    int rm = -1;
    if (ev.why == quest_m53x::kRsRemoved) {
      if (!rt.pidx.built) rt.pidx.Build(f);
      rm = rt.pidx.Classify(*ev.old, f, ev.seen);
      ++rt.rm_class[rm];
      ++(held ? rt.rm_held : rt.rm_drawn);
      if (rm != quest_m53x::kRmPartial) rt.flick.Note(*ev.old, rt.frame_no);  // (a partial match did not go away)
    }
    if (!rt.trace_event_open) {
      if (!rt.trace_left || rt.win < rt.trace_next_win) return;
      --rt.trace_left;
      rt.trace_event_open = true;
      if (const uint32_t every = g_m53x_trace_every.load(std::memory_order_relaxed)) rt.trace_next_win = rt.win + every;
    }
    if (rt.trace_lines >= kM53xTraceLines) {
      ++rt.trace_dropped;
      return;
    }
    ++rt.trace_lines;
    const quest_m53x::XRec& o = *ev.old;
    auto fl = [](const quest_m53x::XRec& r, uint32_t off) { return quest_rage::LoadBeF32(r.id + off); };
    std::string line = fmt::format(
        "win={} present={} post={} why={} model={} wedge={} n={} seen={} old q=({:.6f},{:.6f},{:.6f},{:.6f}) "
        "p=({:.4f},{:.4f},{:.4f}) bucket={} flags={:02X} info={:08X} holder={:08X} drawable={:08X} vt={:08X} "
        "group={:08X} lod0={:08X} models={:08X} count={} ctx={}",
        rt.win + 1, rt.seg_present, int(rt.post), quest_m53x::ReasonName(ev.why), o.Model(), int(o.wedge), ev.n, ev.seen,
        fl(o, 0), fl(o, 4), fl(o, 8), fl(o, 12), fl(o, 16), fl(o, 20), fl(o, 24), int(o.id[37]), int(o.id[38]),
        o.U32(quest_m53x::kIdInfo), o.U32(quest_m53x::kIdHolder), o.U32(quest_m53x::kIdDrawable),
        o.U32(quest_m53x::kIdDrawableVt), o.U32(quest_m53x::kIdShaderGroup), o.U32(quest_m53x::kIdLod0),
        o.U32(quest_m53x::kIdModels),
        uint32_t(o.id[quest_m53x::kIdModelCount]) << 8 | o.id[quest_m53x::kIdModelCount + 1],
        int(o.id[quest_m53x::kIdCtx]));
    if (ev.now) {
      const quest_m53x::XRec& n = *ev.now;
      line += fmt::format(" | new q=({:.6f},{:.6f},{:.6f},{:.6f}) p=({:.4f},{:.4f},{:.4f}) dist={:.3f} bucket={} "
                          "flags={:02X} drawable={:08X} vt={:08X} group={:08X} lod0={:08X} models={:08X} ctx={}",
                          fl(n, 0), fl(n, 4), fl(n, 8), fl(n, 12), fl(n, 16), fl(n, 20), fl(n, 24), ev.dist,
                          int(n.id[37]), int(n.id[38]), n.U32(quest_m53x::kIdDrawable),
                          n.U32(quest_m53x::kIdDrawableVt), n.U32(quest_m53x::kIdShaderGroup),
                          n.U32(quest_m53x::kIdLod0), n.U32(quest_m53x::kIdModels), int(n.id[quest_m53x::kIdCtx]));
    }
    // the deep words: S's (kept since the simulated REBUILD) against now's -- the first difference
    line += fmt::format(" deep_words=old:{},new:{} deep_first_diff={}", ev.old_words, ev.new_words, ev.deep_word);
    if (ev.deep_word >= 0)
      line += fmt::format(" ({} old={:08X} new={:08X})", quest_m53x::DeepWordName(uint32_t(ev.deep_word)),
                          ev.old_word, ev.new_word);
    if (rm >= 0) {  // P1b: the removed entry's class and the frame around it
      const auto& wn = rt.pidx.wedge_n;
      line += fmt::format(" class={} wedge_n=[{},{},{},{}] cam_main_mm={:.1f} thold={} views={}",
                          quest_m53x::RmClassName(uint32_t(rm)), wn[0], wn[1], wn[2], wn[3], rt.cam_main_mm,
                          held ? "hold" : "drawn", rt.n_views);
    }
    QuestLogLong("m53x-trace ", line);
  };
  // (the decide timer covers the strict Decide (with the tracer and the removed classes) and the views only, as in
  // P1; M53xDiag, the head checks and XFlicker are in us=diag)
  const uint64_t t0 = M53xThreadNs();
  const quest_m53x::PlanOut o = rt.eng.Decide(f, in, g, rt.s_dirty, deep, trace);
  rt.s_dirty = false;  // (the event is sticky in the layer now)
  (rt.post ? rt.sim_post : rt.sim_walk)[size_t(f.sim)]++;
  // P1b: the strict decision split by today's frame; the removed entries' returns; the consumer index of a rebuild
  ++(held ? rt.why_held : rt.why_drawn)[o.why];
  ++(held ? rt.sim_held : rt.sim_drawn)[size_t(f.sim)];
  if (f.sim == quest_m53x::XKind::kRebuild) rt.layer_cons = LoadU32(base, kSstConsumerIndex);
  const quest_m53x::XKind sim_strict = f.sim;
  // the views: the simulated REBUILD records them; the simulated DYNAMIC compares them (counted, nothing changes)
  auto views = [&](quest_m53x::XEngine& e, quest_m53x::XKind sim, uint64_t* chg) {
    for (uint32_t c = 0; c < rt.n_views; ++c) {
      if (sim == quest_m53x::XKind::kRebuild) {
        std::memcpy(e.layer.g.view[c], rt.views[c], quest_m53x::kViewBytes);
      } else if ((sim == quest_m53x::XKind::kDynamic || sim == quest_m53x::XKind::kDynamicOracle) &&
                 std::memcmp(e.layer.g.view[c], rt.views[c], quest_m53x::kViewBytes) != 0) {
        ++*chg;
        break;
      }
    }
  };
  views(rt.eng, sim_strict, &rt.view_chg);
  const uint64_t dt = M53xThreadNs() - t0;
  rt.decide_ns += dt, rt.decide_max_ns = std::max(rt.decide_max_ns, dt), ++rt.decide_n;
  {
    const uint64_t c0 = M53xThreadNs();
    rt.flick.Check(rt.eng.prev, rt.frame_no);  // (XPrev = this frame's records now)
    ++rt.frame_no;
    const uint64_t cdt = M53xThreadNs() - c0;
    rt.diag_ns += cdt, rt.diag_max_ns = std::max(rt.diag_max_ns, cdt);
  }
  // P1b: the relaxed simulation on the same records (its own layer / XPrev / release probe; no tracer)
  {
    const uint64_t r0 = M53xThreadNs();
    rt.eng_rx.Decide(f, in, g, rt.s_dirty_rx, deep);
    rt.s_dirty_rx = false;
    (rt.post ? rt.sim_rx_post : rt.sim_rx_walk)[size_t(f.sim)]++;
    views(rt.eng_rx, f.sim, &rt.view_chg_rx);
    const uint64_t rdt = M53xThreadNs() - r0;
    rt.decide_rx_ns += rdt, rt.decide_rx_max_ns = std::max(rt.decide_rx_max_ns, rdt);
  }
  // the line (from this thread: no cross-thread read of the state)
  const uint64_t present = g_m53x_present.load(std::memory_order_relaxed);
  if (present < rt.log_at) return;
  rt.log_at = present + 300;
  auto& st = rt.eng.st;
  using quest_m53x::XKind;
  auto shares = [](const uint64_t* k) {
    uint64_t total = 0;
    for (size_t i = 0; i < size_t(XKind::kCount); ++i) total += k[i];
    const double s = total ? 1.0 / double(total) : 0.0;
    const uint64_t dyn = k[size_t(XKind::kDynamic)] + k[size_t(XKind::kDynamicOracle)];
    // (the frame counts too: a parser need not turn 3-digit shares back into counts)
    return fmt::format("n:{} none:{:.3f} full:{:.3f} rebuild:{:.3f} dynamic:{:.3f} c_none:{} c_full:{} c_rebuild:{} "
                       "c_dynamic:{}",
                       total, double(k[size_t(XKind::kNone)]) * s, double(k[size_t(XKind::kFull)]) * s,
                       double(k[size_t(XKind::kRebuild)]) * s, double(dyn) * s, k[size_t(XKind::kNone)],
                       k[size_t(XKind::kFull)], k[size_t(XKind::kRebuild)], dyn);
  };
  ++rt.win;
  std::string line = fmt::format("win={} mode={} frames={} refused={} sim_walk=[{}] sim_post=[{}] rows=[", rt.win,
                                 quest_m53x::g_on.load(std::memory_order_relaxed), rt.frames, rt.refused,
                                 shares(rt.sim_walk), shares(rt.sim_post));
  for (uint32_t i = 0; i < quest_m53x::kRowCount; ++i) line += fmt::format("{}{}", i ? " " : "", st.rows[i]);
  static const char* kWhy[] = {"none", "no_layer", "global", "dirty", "deep", "removed", "extra"};
  static_assert(sizeof(kWhy) / sizeof(kWhy[0]) == quest_m53x::kWhyCount, "why names");
  line += "] why=[";
  for (uint32_t i = 0; i < quest_m53x::kWhyCount; ++i) line += fmt::format("{}{}:{}", i ? " " : "", kWhy[i], st.why[i]);
  line += "] reasons=[";
  for (uint32_t i = 0; i < quest_m53x::kRsN; ++i)
    line += fmt::format("{}{}:{}", i ? " " : "", quest_m53x::ReasonName(quest_m53x::XReason(i)), st.reasons[i]);
  line += "] walk=[";
  for (uint32_t i = 0; i < quest_m53x::kWalkCount; ++i)
    line += fmt::format("{}{}:{}", i ? " " : "", quest_m53x::WalkFailName(i), rt.walk_by[i]);
  line += "] ref=[";
  for (uint32_t i = 0; i < 8; ++i) line += fmt::format("{}{}:{}", i ? " " : "", kM53xRefNames[i], rt.refused_by[i]);
  const double fr = rt.frames ? double(rt.frames) : 1.0;
  auto avg_us = [](uint64_t ns, uint64_t n) { return n ? double(ns) / double(n) * 1e-3 : 0.0; };
  // P1c: the census of every unknown DLC (observe mode), only when one was seen
  const std::string unk_all = quest_m53x::CensusText(rt.census_win);
  line += "]";
  if (!unk_all.empty()) line += " unk_all=[" + unk_all + "]";
  // P1d: the census's O1 inline steps (ok / zero / bad), only when it made one; the walked frames' taint counters
  const std::string cen_inline = quest_m53x::CensusInlineText(rt.census_win);
  if (!cen_inline.empty()) line += " cen_inline=[" + cen_inline + "]";
  // the P1d kinds the census met on every census frame (shape = every ctx_shape it met, not only a frame's first
  // refusal), and the census walk's statics / tainted statics on the REFUSED frames; 'taint=' below counts the
  // walk-ok frames only
  const std::string cen_p1d = quest_m53x::CensusP1dText(rt.census_win);
  if (!cen_p1d.empty()) line += " cen_p1d=[" + cen_p1d + "]";
  const std::string cen_ref = quest_m53x::CensusRefText(rt.census_win);
  if (!cen_ref.empty()) line += " cen_ref=[" + cen_ref + "]";
  // P1e: what the P1e rules give on every census frame (walk-ok or refused): statics / candidates / overflows / lost,
  // the lost split by the first taint kind of the segment and, per kind, the statics after any DLC of it; the inline
  // casters the walk stepped per kind
  const std::string p1e = quest_m53x::CensusP1eText(rt.census_win);
  if (!p1e.empty()) {
    const auto& c = rt.census_win;
    line += " p1e=[" + p1e + "] p1e_by=[" +
            quest_m53x::CensusKindText(c.e_by, quest_m53x::kTkCount, quest_m53x::TaintKindName) + "] p1e_after=[" +
            quest_m53x::CensusKindText(c.e_after, quest_m53x::kTkCount, quest_m53x::TaintKindName) + "] p1e_inl=[" +
            quest_m53x::CensusKindText(c.e_inl, quest_m53x::kIkCount, quest_m53x::InlKindName) + "]";
    // the walk-ok frames alone, the overflow causes and the largest context (tainted statics included), every
    // static's grcState-24 case (gate open, or the last writer when closed)
    line += " p1e_ok=[" + quest_m53x::CensusP1eOkText(c) + "] p1e_ovf=[" + quest_m53x::CensusP1eOvfText(c) +
            "] p1e_g24=[" + quest_m53x::CensusP1eG24Text(c) + "]";
  }
  line += fmt::format(" taint=[statics:{} dlcs:{}]", rt.tainted, rt.taints);
  rt.tainted = rt.taints = 0;
  rt.census_win.Reset();
  line += fmt::format(
      " recs/f={:.1f} skip={} extra={} e={} dyn={} state={} unk=vt:{:08X},exec:{:08X},fn:{:08X},off:{:X},why:{} walk_fail={} post_frames={} "
      "late_chg(walk)={} bad_reads={} view_chg={} forced_chg={} ack_wait={} deep_fail={} deep_chg={} dirty={} "
      "ctx_overflow={} multi_seg={} end_missing={} thread_bad={} hold={} rel_overflow={} trace_dropped={} "
      "us=walk:{:.1f}/{:.1f},static:{:.1f}/{:.1f},decide:{:.1f}/{:.1f} (avg/max per frame; recorder: not built)",
      double(rt.recs) / fr, st.skip, st.extra, st.e_size, rt.dyn, rt.state, rt.unk_vt, rt.unk_exec, rt.unk_fn,
      rt.unk_off, quest_m53x::WalkFailName(rt.unk_fail),
      rt.frames - rt.refused - rt.walk_by[quest_m53x::kWalkOk], rt.post_frames, rt.late_chg, rt.bad_reads,
      rt.view_chg, rt.forced_chg, st.ack_wait, st.deep_fail, st.deep_chg, st.dirty, st.ctx_overflow, rt.multi_seg,
      rt.end_missing, rt.thread_bad.exchange(0, std::memory_order_relaxed), rt.hold, rt.rel_overflow,
      rt.trace_dropped, avg_us(rt.walk_ns, rt.walk_n), double(rt.walk_max_ns) * 1e-3,
      avg_us(rt.static_ns, rt.static_n), double(rt.static_max_ns) * 1e-3, avg_us(rt.decide_ns, rt.decide_n),
      double(rt.decide_max_ns) * 1e-3);
  QuestLogLong("m53x: ", line);
  // P1b lines: m53x-g = the global key and the window heads, the relaxed simulation; m53x-r = the strict decision
  // by today's frame (held / drawn) and the removed events. Only non-zero entries of the field / bin lists are
  // printed.
  auto fields = [](const uint64_t* v) {
    std::string s;
    for (uint32_t i = 0; i < quest_m53x::kGfCount; ++i)
      if (v[i]) s += fmt::format("{}{}:{}", s.empty() ? "" : " ", quest_m53x::GFieldName(i), v[i]);
    return s;
  };
  auto bins = [](const uint64_t* v) {
    std::string s;
    for (uint32_t i = 0; i < kM53xBins; ++i)
      if (v[i]) s += fmt::format("{}+{}:{}", s.empty() ? "" : " ", 16 * i, v[i]);
    return s;
  };
  auto whys = [](const uint64_t* v) {
    std::string s;
    for (uint32_t i = 0; i < quest_m53x::kWhyCount; ++i) s += fmt::format("{}{}:{}", i ? " " : "", kWhy[i], v[i]);
    return s;
  };
  std::string vh;
  for (uint32_t i = 0; i <= quest_m53x::kMaxCasc; ++i)
    if (rt.views_hist[i]) vh += fmt::format("{}{}:{}", vh.empty() ? "" : " ", i, rt.views_hist[i]);
  QuestLogLong(
      "m53x-g: ",
      fmt::format("win={} frames={} gd_frames={} gdiff_layer=[{}] gbin_layer=[{}] out176_only={} in176={} nonslot_only={} "
                  "gd_prev_frames={} gdiff_prev=[{}] gbin_prev=[{}] pc_same={} par_diff={} slot_moved={} "
                  "slot_moved_bin=[{}] views=[{}] params={} head_bad={} head_pflag={} head_late={} head_none={} hh_mismatch={} "
                  "relaxed_mask=hypothesis sim_walk_relaxed=[{}] sim_post_relaxed=[{}] why_relaxed=[{}] "
                  "view_chg_relaxed={} us=diag:{:.1f}/{:.1f},decide_relaxed:{:.1f}/{:.1f} (SIMULATION with a "
                  "HYPOTHESIS mask: readers of the masked slot bytes are not excluded; the rule is the strict key)",
                  rt.win, rt.frames, rt.gd_frames, fields(rt.gd_layer), bins(rt.gbin_layer), rt.out176_only, rt.in176,
                  rt.nonslot_only,
                  rt.gd_prev_frames, fields(rt.gd_prev), bins(rt.gbin_prev), rt.pc_same, rt.par_diff, rt.slot_moved,
                  bins(rt.slot_moved_bin), vh, rt.params, rt.head_bad, rt.head_pflag, rt.head_late, rt.head_none, rt.hh_mismatch,
                  shares(rt.sim_rx_walk), shares(rt.sim_rx_post), whys(rt.eng_rx.st.why), rt.view_chg_rx,
                  avg_us(rt.diag_ns, rt.decide_n), double(rt.diag_max_ns) * 1e-3, avg_us(rt.decide_rx_ns, rt.decide_n),
                  double(rt.decide_rx_max_ns) * 1e-3));
  QuestLogLong(
      "m53x-r: ",
      fmt::format("win={} why_held=[{}] why_drawn=[{}] sim_held=[{}] sim_drawn=[{}] removed_by=[{}:{} {}:{} {}:{} "
                  "{}:{}] removed_held={} removed_drawn={} flicker=[next:{} le{}:{} gone:{} dup:{} pending:{} "
                  "dropped:{}]",
                  rt.win, whys(rt.why_held), whys(rt.why_drawn), shares(rt.sim_held), shares(rt.sim_drawn),
                  quest_m53x::RmClassName(0), rt.rm_class[0], quest_m53x::RmClassName(1), rt.rm_class[1],
                  quest_m53x::RmClassName(2), rt.rm_class[2], quest_m53x::RmClassName(3), rt.rm_class[3], rt.rm_held,
                  rt.rm_drawn, rt.flick.next, quest_m53x::XFlicker::kWin, rt.flick.le_win, rt.flick.gone,
                  rt.flick.dup, rt.flick.pend.size(), rt.flick.dropped));
  rt.eng_rx.st = quest_m53x::XStats{};
  rt.params = rt.head_bad = rt.head_pflag = rt.head_late = rt.head_none = rt.hh_mismatch = 0;
  rt.unk_vt = rt.unk_exec = rt.unk_fn = rt.unk_fail = rt.unk_off = 0;
  rt.gd_frames = rt.gd_prev_frames = rt.out176_only = rt.in176 = rt.nonslot_only = rt.pc_same = rt.par_diff = rt.slot_moved = 0;
  rt.view_chg_rx = rt.decide_rx_ns = rt.decide_rx_max_ns = rt.diag_ns = rt.diag_max_ns = 0;
  rt.rm_held = rt.rm_drawn = 0;
  rt.flick.next = rt.flick.le_win = rt.flick.gone = rt.flick.dropped = rt.flick.dup = 0;
  for (auto& v : rt.gd_layer) v = 0;
  for (auto& v : rt.gd_prev) v = 0;
  for (auto& v : rt.gbin_layer) v = 0;
  for (auto& v : rt.gbin_prev) v = 0;
  for (auto& v : rt.slot_moved_bin) v = 0;
  for (auto& v : rt.views_hist) v = 0;
  for (auto& v : rt.why_held) v = 0;
  for (auto& v : rt.why_drawn) v = 0;
  for (auto& v : rt.sim_held) v = 0;
  for (auto& v : rt.sim_drawn) v = 0;
  for (auto& v : rt.sim_rx_walk) v = 0;
  for (auto& v : rt.sim_rx_post) v = 0;
  for (auto& v : rt.rm_class) v = 0;
  st = quest_m53x::XStats{};
  rt.frames = rt.refused = rt.post_frames = rt.multi_seg = rt.end_missing = rt.late_chg = rt.bad_reads = 0;
  rt.view_chg = rt.forced_chg = rt.recs = rt.dyn = rt.state = rt.hold = rt.rel_overflow = rt.trace_dropped = 0;
  rt.walk_ns = rt.walk_max_ns = rt.walk_n = rt.static_ns = rt.static_max_ns = rt.static_n = 0;
  rt.decide_ns = rt.decide_max_ns = rt.decide_n = 0;
  for (auto& v : rt.refused_by) v = 0;
  for (auto& v : rt.walk_by) v = 0;
  for (auto& v : rt.sim_walk) v = 0;
  for (auto& v : rt.sim_post) v = 0;
}

// D3DResource_Release (the guest's last reference; `resource` = the D3D object): the render thread probes it.
void M53xNoteRelease(uint32_t resource) { g_m53x_rel.Note(resource); }

// Present (called from M53OnPresent's thread): the Present count on every Present (one relaxed fetch_add, also when
// off), the cvar latch every 8th.
void M53xOnPresent() {
  static uint32_t countdown = 0;
  g_m53x_present.fetch_add(1, std::memory_order_relaxed);
  if (countdown--) return;
  countdown = 7;
  uint32_t mode = REXCVAR_GET(gta4_quest_m53x);
  const uint32_t was = quest_m53x::g_on.load(std::memory_order_relaxed);
  if (mode == 2) {
    static bool said = false;
    if (!said)
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53x: mode 2 (live) is not built yet: running as 1");
    said = true;
    mode = 1;
  }
  g_m53x_trace_k.store(REXCVAR_GET(gta4_quest_m53x_trace), std::memory_order_relaxed);
  if (mode)  // (off: no new work on the Present beyond what step 1 did)
    g_m53x_trace_every.store(REXCVAR_GET(gta4_quest_m53x_trace_every), std::memory_order_relaxed);
  if (mode == was) return;
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53x: mode=%u (0 off, 1 observe)", mode);
  g_m53x_gen.fetch_add(1, std::memory_order_relaxed);  // (the owner is claimed again by the next cascade begin)
  if (mode && !g_m53x_rt.load(std::memory_order_acquire)) {
    auto* rt = new M53xRt();  // (kept for the process: the hooks may hold it while the mode flips)
    rt->gen = UINT32_MAX;  // (the first begin takes the generation and the trace budget)
    g_m53x_rt.store(rt, std::memory_order_release);
  }
  quest_m53x::g_on.store(mode, std::memory_order_relaxed);
}
}  // namespace
#endif  // __ANDROID__
