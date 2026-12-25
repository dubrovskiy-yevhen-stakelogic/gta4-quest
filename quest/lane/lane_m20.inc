// M2-0 "census and cost probe" (gta4_quest_lane bit 1, LOG ONLY): the renderer glue. Included by graphics_system.cpp
// inside rex::graphics::gta4_native after lane_writer.inc and before lane_census.inc (its LaneLines prints the m20
// line). The std-only parts (tail state machine, coverage table, frame tally, Set*-delta compare, LaneMem) are
// lane_m20_plan.h (host test quest/lane/tests/lane_m20_tests.cpp).
//
// NO BEHAVIOUR CHANGE. Every hook below only reads the real path's state and writes census state of its own: the
// worker expands, writes windows and retains every record as today; the recorder prepares, walks and records every
// command as today. With gta4_quest_lane 0 (or without bit 1) the worker runs nothing (the census hooks are bit-1
// only; the span loop tests g_lane_m20_cold_arm, never set) and the recorder tests one latched bool per hook
// (lane_m20_r_; PFT: one local bool per walk, tested per draw).
//
// WORKER (LaneM20Record, per lean record from LaneCensusRecord; after the real writer's step, before retain):
//   gates 1-7 of section 1.2 as M2 would evaluate them at admission, against the tail's head (a tail is open) or the
//   candidate head (the previous record's expansion, when it is the assembly's last command -- nothing retained
//   since -- and was not itself laned). Gate 4 compares the head's (material, fixed, targets) ids and draw word,
//   the snapshot's VS / PS / declaration objects, the run-key facts (lane_facts.inc; both records' M1 guard must
//   hold -- bit 4 serves record-made facts only then), booleans / device / bool revision; gate 5 the member's
//   pipeline snapshot with the head's outside the delta and the delta with the record (lane_m20_plan.h
//   LaneSetDeltaSame + the XCHECK set); gate 6 the record's phase with the worker's stack top and the head's; gate 7
//   the texset stages' resources (guest snapshot, not GPU-produced, no packed alias). Gates 8 (LaneCover, new
//   tails, horizon 8) and 9 (the real writer's placement; a new tail needs the step's p.head, LaneStepHead) in
//   LaneWouldStep. Two worlds: K 8 (the coverage table, the realistic L -- the one the recorder follows) and K 0
//   (no coverage: every admissible member). The K 8 tails go into the assembly's LaneM20Frame (head + members by
//   record index), which follows its frame through SwapAssemblyFrame. 1 of 64 records: the classifier up to the K 8
//   verdict timed (gate_ns, by verdict member / other, with an empty clock pair: gate_clk_ns).
//   COST PROBE (LaneM20MemBuild: M2's LaneMem from the record's interns, timed, plus an empty clock pair). Warm: 1 of
//   64 K-8 members, right after the classifier (the expansion, the facts and the gates have read the same interns:
//   a lower bound, mem_probe_ns / clk_ns). Cold: 1 of 64 K-8 members arms a sample of the NEXT record taken in the
//   span loop before QuestLeanExpandRecord touches it (LaneM20ColdProbe; only the material memo is read first, as
//   M2's gate 3 would), kept when that record turns out a K-8 member (mem_cold_ns / cold_clk_ns; cold_skip: samples
//   of records that were not). lane_summary takes the larger net value. Resource reads (IB flags / payload, VB / IB
//   generations, the feed key) are the recorder's proof (section 1.1): not in the build.
// RECORDER (the frame's LaneM20Frame, read and marked; tallied in ClearNativeFrameCommands):
//   PFT: each member's P4a keyed bind outcome (in-frame / cross-frame / miss / never asked) and the hit path's ns
//     (1 of 8 member calls timed);
//   NdAfLiveDraw: a head reached the live hook with no run open (kTailHook), a run opened (kTailOpen); an accept cut
//     of a G-buffer head is a key-level coverage stop (-2);
//   NdAfHeadIssue: gated (kTailGated); after the walk, LaneM20MarkWalk (each member proven at its place by its own
//     tail's walk: kOutOwnProof; the others' late cause from the stop) and the coverage update of every G-buffer
//     walk (lane_m20_plan.h LaneCoverDeltaOfWalk: a full walk that stopped inside the tail is -2), per reason;
//   NdAfHeadSkip: the member was served by a head today (kOutServed; served for M2 only with kOutOwnProof);
//   after NdR3PlanFrame: the record-time frame-off reasons M2 would send every tail late on (ND census, gcull,
//     debug draw drop, ND stats, R3 old path, a non-indexed backend, GPU attribution modes);
//   ClearNativeFrameCommands: LaneM20TallyFrame -> the counters the worker's line prints (single writer at a time:
//     the recorder, or the worker while the recorder is idle).
// LINES (every ~5 s with the other GTA4LANE lines, bit 1; each < 1 KB):
//   lane m20 wf=<worker frames> rf=<recorder frames tallied> would_pf=<K 8 members> would_k0_pf= tails_pf=
//     tails_k0_pf= adm_fail[frame,rec,pre,mat,iso,head,obj,core,bool,setdelta,phase,dyntex,cover,link,place]=<pf..>
//     markers_after_pf=<records past gates 1-3 placed right after a render phase marker whose previous record has
//     the same (targets, material, fixed): members a marker cut off> cover hit/miss=<n>/<n>
//     cover_pub upd/ins/ev/ref=<n>/<n>/<n>/<n> mem_probe_ns(1/64)=<ns incl. one clock read> clk_ns=<ns> mem_n=<n>
//     rwould_pf=<members tallied> would_served_pf= late_pf= late_served_pf=<late members today's walk served>
//     served_other_pf=<members today's walk served but not their own tail's walk>
//     would_late_pf[cover,key_suffix,pft,frameoff,unreached,marker,pred,other_head]=<pf..>
//     bind_member[in,xf,miss,gate,none]=<pf..> p4a_hit_ns=<ns, gross: one clock read> p4a_n=<n> proven0_pf=
//     head_exit_pf[hook,noopen,gated]= rtails_pf= frameoff_frames= foreign=
//   lane m21 wf= cover_absent=<new-tail asks of a key no walk published>
//     cover_pub_why[ok,between,end,flags,binding,draw,pipeline,stream,key,count,window,stencil,shared,cut,tail_stop]=
//     <publishes per walk reason; cut = NdAfLiveAccept cut, tail_stop = a full walk that stopped inside the tail>
//     gate_ns(1/64)[member,other]=<ns> gate_n[member,other]=<n> gate_clk_ns=<ns> mem_cold_ns(1/64)=<ns>
//     cold_clk_ns=<ns> cold_n=<n> cold_skip=<n>
//   quest/tools/m47/lane_summary.py projects section 12 from them (trough) and prints GO / NO-GO / INVALID.

namespace {
constexpr bool LaneM20HwMirrors() {
  const int lane[] = {quest_lane::kLaneHwOk,      quest_lane::kLaneHwBetween, quest_lane::kLaneHwEnd,
                      quest_lane::kLaneHwFlags,   quest_lane::kLaneHwBinding, quest_lane::kLaneHwDraw,
                      quest_lane::kLaneHwPipeline, quest_lane::kLaneHwStream, quest_lane::kLaneHwKey,
                      quest_lane::kLaneHwCount,   quest_lane::kLaneHwWindow,  quest_lane::kLaneHwStencil,
                      quest_lane::kLaneHwShared,  quest_lane::kLaneHwWhyCount};
  // (S2: the head-proof reasons after kNdAfHeadShared -- due / trip / list / link68 / native -- are returned only by a
  // G native's proof, on walk frames, which lane m20 frames never are: the G frame reason kGfM20 keeps 16384 off
  // there. The mirror covers the command proof's reasons, which end at kNdAfHeadShared.)
  const int nd[] = {kNdAfHeadOk,       kNdAfHeadBetween, kNdAfHeadEnd,    kNdAfHeadFlags,  kNdAfHeadBinding,
                    kNdAfHeadDraw,     kNdAfHeadPipeline, kNdAfHeadStream, kNdAfHeadKey,    kNdAfHeadCount,
                    kNdAfHeadWindow,   kNdAfHeadStencil, kNdAfHeadShared, kNdAfHeadShared + 1};
  for (int i = 0; i < 14; ++i)
    if (lane[i] != nd[i]) return false;
  return true;
}
static_assert(LaneM20HwMirrors(), "lane_m20_plan.h mirrors nd_af_head.h NdAfHeadWhy");

quest_lane::LaneM20Frame g_lane_m20_asm;  // render worker: the assembly's would-be tails
quest_lane::LaneM20Frame g_lane_m20_frm;  // the frame being recorded (SwapAssemblyFrame hands it over)
quest_lane::LaneCover g_lane_cover;       // simulated coverage: recorder writes, worker reads (~32 KiB .bss)
constexpr uint32_t kLaneCoverHorizon = 8;  // section 1.5 K (gta4_quest_lane_k's default, M2 S2)

// One lean record as M2's admission sees it (the member's own facts, or a head's).
struct LaneM20Rec {
  bool valid = false;
  uint64_t id = 0;  // frame << 32 | record
  uint64_t targets_id = 0, fixed_id = 0, material_id = 0;
  uint32_t draw_word = 0;
  quest_lane::LaneCoreFacts core{};
  bool have_core = false;
  bool guard_ok = false;  // the M1 guard: the worker's Set* state resolves the material's objects (lane_facts.inc)
  bool placed = false;    // the real writer's stamp of its own step (window offset, q)
  uint32_t win = 0, q = 0;
  const void* snap = nullptr;  // the expansion's pipeline snapshot (alive while the expansion is in the assembly)
  const void* vs = nullptr;
  const void* ps = nullptr;
  const void* decl = nullptr;
  uint32_t vb = 0, pb = 0, device = 0;
  uint64_t bool_rev = 0;  // quest_lean_bool_revision_ after its expansion
  uint32_t phase = 0, phase_object = 0;
};
// One coverage horizon's would-be tails.
struct LaneM20World {
  quest_lane::LaneWouldTail tail;
  LaneM20Rec head;
  bool prev_member = false;  // the previous record was laned (its expansion would not exist: no head candidate)
  bool tagged = false;       // the open tail went into the assembly's LaneM20Frame (K 8 only)
};
struct LaneM20WorkerState {
  bool frame_ok = false;  // gate 1's per-frame part (LaneM20WorkerLatch)
  bool vc_cvar = false;   // gta4_native_vertex_cache_order (LaneMem VcCvar / VcIndep)
  bool sep = false, sep_known = false;  // separateStencilMaskRef
  LaneM20Rec prev;        // the previous record (the candidate head)
  LaneM20World k8, k0;
  uint32_t probe_tick = 0, cold_tick = 0, gate_tick = 0;
  uint32_t probe_at = 0;
  std::array<quest_lane::LaneMem, 64> probe_ring{};  // where the probe's LaneMem builds land (M2: a parallel vector)
};
LaneM20WorkerState g_lane_m20_ws;  // render worker only
struct LaneM20WorkerCounts {
  uint64_t recs = 0;
  std::array<uint64_t, quest_lane::kAdmCount> adm{};  // K 8 verdicts (kAdmOk = members)
  uint64_t would_k0 = 0, tails = 0, tails_k0 = 0;
  uint64_t markers_after = 0;
  uint64_t cover_hit = 0, cover_miss = 0, cover_absent = 0;
  uint64_t mem_ns = 0, mem_n = 0, clk_ns = 0;            // warm LaneMem probe
  uint64_t cold_ns = 0, cold_n = 0, cold_clk_ns = 0, cold_skip = 0;  // cold LaneMem probe
  std::array<uint64_t, 2> gate_ns{}, gate_n{};          // classifier to the K 8 verdict: [member, other]
  uint64_t gate_clk_ns = 0;
};
LaneM20WorkerCounts g_lane_m20_wc;  // render worker (window)

// Recorder -> the worker's line (relaxed; one writer at a time).
std::array<std::atomic<uint64_t>, quest_lane::kT20Count> g_lane_m20_r{};
std::array<uint64_t, quest_lane::kT20Count> g_lane_m20_r_seen{};
// Coverage publishes per reason: the 13 walk reasons, then an accept cut, then a full walk stopped inside the tail.
constexpr uint32_t kR20PubCut = quest_lane::kLaneHwWhyCount, kR20PubTailStop = kR20PubCut + 1,
                   kR20PubN = kR20PubTailStop + 1;
enum : uint32_t {
  kR20CoverUpd,
  kR20CoverIns,
  kR20CoverEvict,
  kR20CoverRefused,
  kR20P4aNs,
  kR20P4aN,
  kR20PubWhy0,
  kR20Count = kR20PubWhy0 + kR20PubN
};
std::array<std::atomic<uint64_t>, kR20Count> g_lane_m20_rx{};
std::array<uint64_t, kR20Count> g_lane_m20_rx_seen{};
uint32_t g_lane_m20_p4a_tick = 0;  // recorder: 1 of 8 member binds timed
bool g_lane_m20_consumed = false;  // LaneM20Line took the recorder deltas since the last window reset

// The cold LaneMem sample (render worker): armed by LaneM20Record (1 of 64 K-8 members) for the next record, taken by
// LaneM20ColdProbe in the span loop before that record's expansion, kept by its LaneM20Record when it is a member.
bool g_lane_m20_cold_arm = false;
struct LaneM20Cold {
  bool valid = false;
  uint64_t id = 0, ns = 0, clk = 0;
};
LaneM20Cold g_lane_m20_cold;

// LaneMem probe memos (render worker): the exact required-stream mask per (material, registry generation) -- M2's
// member build keeps it per material -- and the compact shared-key span per (VS, declaration, stride, stream).
struct LaneM20Streams {
  uint32_t mask = 0;
  uint32_t ok = 0;
};
quest_lane::LaneMemo<quest_lane::LaneMatKey, LaneM20Streams, 1024> g_lane_m20_stream_memo;
struct LaneM20SpanKey {
  uint64_t vs_hash = 0, decl_hash = 0;
  uint32_t stride = 0, stream = 0;
};
struct LaneM20Span {
  uint32_t off = 0, span = 0;
  uint32_t compact = 0, pad = 0;
};
quest_lane::LaneMemo<LaneM20SpanKey, LaneM20Span, 512> g_lane_m20_span_memo;

// The coverage key of a head (its quest_draw_key / record interns): (targets, material, fixed).
inline uint64_t LaneM20CoverKeyOf(uint64_t targets_id, uint64_t material_id, uint64_t fixed_id) {
  return quest_lane::LaneCoverKey(targets_id, material_id, fixed_id);
}
inline void LaneM20CoverNote(quest_lane::LaneCover::Result r) {
  switch (r) {
    case quest_lane::LaneCover::kUpdated: LaneBump(g_lane_m20_rx[kR20CoverUpd]); break;
    case quest_lane::LaneCover::kInserted: LaneBump(g_lane_m20_rx[kR20CoverIns]); break;
    case quest_lane::LaneCover::kEvicted: LaneBump(g_lane_m20_rx[kR20CoverEvict]); break;
    default: LaneBump(g_lane_m20_rx[kR20CoverRefused]); break;
  }
}

// ---- PFT (graphics_system.cpp PrepareFrameTextures' walk; the recorder, before RecordNativeFrame) ----
// A would-be member of the frame being prepared (null: not one).
inline quest_lane::LaneM20Slot* LaneM20PftMember(uint64_t quest_lean_record) {
  quest_lane::LaneM20Slot* s = g_lane_m20_frm.At(quest_lean_record);
  return s && s->tag == quest_lane::kRecMember ? s : nullptr;
}
// 1 of 8 member binds timed: the start (0: not timed).
inline uint64_t LaneM20PftStart() { return (g_lane_m20_p4a_tick++ & 7u) == 0 ? QcpuNowNs() : 0; }
// The member's keyed-bind outcome: 0 in-frame, 1 cross-frame, 2 fallback (miss), 3 never asked (gate). A timed hit
// adds its ns (the hit path M2's LanePftTail runs per member).
inline void LaneM20PftNote(quest_lane::LaneM20Slot& s, int outcome, uint64_t t0) {
  static constexpr uint8_t kBits[4] = {quest_lane::kOutPftIn, quest_lane::kOutPftXf, quest_lane::kOutPftMiss,
                                       quest_lane::kOutPftGate};
  s.out |= kBits[outcome & 3];
  if (t0 && outcome <= 1) {
    LaneBump(g_lane_m20_rx[kR20P4aNs], QcpuNowNs() - t0);
    LaneBump(g_lane_m20_rx[kR20P4aN]);
  }
}

// The worker's window restarts (LaneResetWindow): the recorder counters' baseline moves to now -- unless LaneM20Line
// just took the deltas (its baseline is already now; a second snapshot would drop the recorder's bumps in between).
void LaneM20ResetWindow() {
  g_lane_m20_wc = {};
  if (!g_lane_m20_consumed) {
    for (uint32_t i = 0; i < quest_lane::kT20Count; ++i)
      g_lane_m20_r_seen[i] = g_lane_m20_r[i].load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < kR20Count; ++i)
      g_lane_m20_rx_seen[i] = g_lane_m20_rx[i].load(std::memory_order_relaxed);
  }
  g_lane_m20_consumed = false;
}

// The m20 and m21 lines of a window of `frames` worker frames (consume the recorder counters' deltas).
std::string LaneM20Line(uint64_t frames) {
  g_lane_m20_consumed = true;
  using namespace quest_lane;
  const LaneM20WorkerCounts& c = g_lane_m20_wc;
  const double pf = frames ? 1.0 / double(frames) : 0.0;
  std::array<uint64_t, kT20Count> d{};
  for (uint32_t i = 0; i < kT20Count; ++i) {
    const uint64_t v = g_lane_m20_r[i].load(std::memory_order_relaxed);
    d[i] = v - g_lane_m20_r_seen[i];
    g_lane_m20_r_seen[i] = v;
  }
  std::array<uint64_t, kR20Count> x{};
  for (uint32_t i = 0; i < kR20Count; ++i) {
    const uint64_t v = g_lane_m20_rx[i].load(std::memory_order_relaxed);
    x[i] = v - g_lane_m20_rx_seen[i];
    g_lane_m20_rx_seen[i] = v;
  }
  const uint64_t rf = d[kT20Frames];
  const double rpf = rf ? 1.0 / double(rf) : 0.0;
  const auto list = [](const uint64_t* v, size_t n, double scale) {
    std::string s;
    for (size_t i = 0; i < n; ++i) {
      if (i) s += ',';
      s += fmt::format("{:.1f}", double(v[i]) * scale);
    }
    return s;
  };
  const auto raw = [](const uint64_t* v, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) {
      if (i) s += ',';
      s += fmt::format("{}", v[i]);
    }
    return s;
  };
  return fmt::format(
      "lane m20 wf={} rf={} would_pf={:.1f} would_k0_pf={:.1f} tails_pf={:.1f} tails_k0_pf={:.1f} "
      "adm_fail[frame,rec,pre,mat,iso,head,obj,core,bool,setdelta,phase,dyntex,cover,link,place]={} "
      "markers_after_pf={:.1f} cover hit/miss={}/{} cover_pub upd/ins/ev/ref={}/{}/{}/{} "
      "mem_probe_ns(1/64)={:.0f} clk_ns={:.0f} mem_n={} rwould_pf={:.1f} would_served_pf={:.1f} late_pf={:.1f} "
      "late_served_pf={:.1f} served_other_pf={:.1f} "
      "would_late_pf[cover,key_suffix,pft,frameoff,unreached,marker,pred,other_head]={} "
      "bind_member[in,xf,miss,gate,none]={} p4a_hit_ns={:.0f} p4a_n={} proven0_pf={:.1f} "
      "head_exit_pf[hook,noopen,gated]={} rtails_pf={:.1f} frameoff_frames={} foreign={}",
      frames, rf, double(c.adm[kAdmOk]) * pf, double(c.would_k0) * pf, double(c.tails) * pf,
      double(c.tails_k0) * pf, list(c.adm.data() + 1, kAdmCount - 1, pf), double(c.markers_after) * pf,
      c.cover_hit, c.cover_miss, x[kR20CoverUpd], x[kR20CoverIns], x[kR20CoverEvict], x[kR20CoverRefused],
      c.mem_n ? double(c.mem_ns) / double(c.mem_n) : 0.0, c.mem_n ? double(c.clk_ns) / double(c.mem_n) : 0.0,
      c.mem_n, double(d[kT20Would]) * rpf, double(d[kT20Served]) * rpf, double(d[kT20Late]) * rpf,
      double(d[kT20LateServed]) * rpf, double(d[kT20ServedOther]) * rpf, list(d.data() + kT20LateCause0, kLateCount, rpf),
      list(d.data() + kT20BindIn, 5, rpf), x[kR20P4aN] ? double(x[kR20P4aNs]) / double(x[kR20P4aN]) : 0.0,
      x[kR20P4aN], double(d[kT20Proven0]) * rpf, list(d.data() + kT20ExitHook, 3, rpf),
      double(d[kT20Tails]) * rpf, d[kT20FrameOff], d[kT20Foreign]) +
         '\n' +
         fmt::format(
             "lane m21 wf={} cover_absent={} "
             "cover_pub_why[ok,between,end,flags,binding,draw,pipeline,stream,key,count,window,stencil,shared,cut,"
             "tail_stop]={} gate_ns(1/64)[member,other]={:.0f},{:.0f} gate_n[member,other]={},{} gate_clk_ns={:.0f} "
             "mem_cold_ns(1/64)={:.0f} cold_clk_ns={:.0f} cold_n={} cold_skip={}",
             frames, c.cover_absent, raw(x.data() + kR20PubWhy0, kR20PubN),
             c.gate_n[0] ? double(c.gate_ns[0]) / double(c.gate_n[0]) : 0.0,
             c.gate_n[1] ? double(c.gate_ns[1]) / double(c.gate_n[1]) : 0.0, c.gate_n[0], c.gate_n[1],
             c.gate_n[0] + c.gate_n[1] ? double(c.gate_clk_ns) / double(c.gate_n[0] + c.gate_n[1]) : 0.0,
             c.cold_n ? double(c.cold_ns) / double(c.cold_n) : 0.0,
             c.cold_n ? double(c.cold_clk_ns) / double(c.cold_n) : 0.0, c.cold_n, c.cold_skip);
}
}  // namespace

// ---------------------------------------------------------------- render worker --
// LaneWorkerPresent with bit 1 latched: gate 1's per-frame part for the next assembly frame (section 1.2: nd_runs >=
// 2; the lean head bit and the lite bits 2 | 4 | 256; F1 / P5 off; C1w off; the assembled constant bound; lean
// stats and E4 off). Pipelined recording and a pending C1w carry are tested per record; bits 16 / 2 are M2's own
// (the census runs with bit 1 alone).
void Gta4NativeGraphicsSystem::LaneM20WorkerLatch() {
  LaneM20WorkerState& s = g_lane_m20_ws;
  constexpr uint32_t kLean = kNdAfLeanHead | kNdAfLeanFacts | kNdAfLeanSh | kNdAfLeanRLite;
  s.frame_ok = REXCVAR_GET(gta4_quest_nd_runs) >= 2 && (REXCVAR_GET(gta4_quest_nd_runs_lean) & kLean) == kLean &&
               REXCVAR_GET(gta4_quest_m46) == 0 && REXCVAR_GET(gta4_quest_p5) == 0 && !c1w_on_ &&
               REXCVAR_GET(gta4_native_assembly_constant_bound) && !quest_lean_worker_mode_ &&
               REXCVAR_GET(gta4_quest_e4) == 0;
  s.vc_cvar = REXCVAR_GET(gta4_native_vertex_cache_order);
  if (!s.sep_known && provider_) {
    const auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    s.sep = vulkan_provider->vulkan_device()->properties().separateStencilMaskRef;
    s.sep_known = true;
  }
}

// A tail ends without a record (a frame end, a span end, a C1w-dropped record): both worlds close, the previous
// record is no head candidate.
void Gta4NativeGraphicsSystem::LaneM20Break() {
  LaneM20WorkerState& s = g_lane_m20_ws;
  for (LaneM20World* w : {&s.k8, &s.k0}) {
    w->tail.Close();
    w->prev_member = false;
    w->tagged = false;
  }
  s.prev.valid = false;
  g_lane_m20_cold_arm = false;  // a cold sample is of the record right after a member
  g_lane_m20_cold.valid = false;
}

// SwapAssemblyFrame (worker, recorder idle): the would-be tails follow their frame; a new assembly latches bit 1.
void Gta4NativeGraphicsSystem::LaneM20Swap(bool assembly_empty) {
  const bool census = (g_lane_w & quest_lane::kBitCensus) != 0;
  if (!census && !g_lane_m20_asm.on && !g_lane_m20_frm.on) [[likely]] return;
  const bool latch = assembly_empty && census && pipelined_recording_;
  quest_lane::LaneM20SwapFrames(g_lane_m20_asm, g_lane_m20_frm, assembly_empty, latch);
  if (latch && g_lane_m20_asm.recs.capacity() < 8192) [[unlikely]] {
    g_lane_m20_asm.recs.reserve(8192);
    g_lane_m20_asm.tails.reserve(2048);
  }
  // A swap moves the assembly (empty now, or the restored partial frame): no tail continues across it.
  LaneM20Break();
}

// One LaneMem build (the cost probe): M2's member record from a record's interns only -- the NdRec1Heavy /
// NdRec1WorkerWrite expressions on intern inputs; resource-dependent parts (IB flags, payload, VB / IB generations,
// the feed key) stay with the recorder's proof (section 1.1), so DrawOk here is its intern part (an uncapped
// triangle list, no restart, a count) -- timed (`ns`, incl. one clock read), plus an empty clock pair (`clk`).
// `vs` / `ps` / `decl_hash`: the material facts (LaneMaterialFacts); `mask_flags`: the record's NdCmd mask flags.
// The required-stream memo is per material (M2's build keeps it so); the compact shared-key span memo per (VS,
// declaration, stride, stream) -- its rare miss reads `span_src` (the expansion's snapshot, equal to the head's by
// gate 5; M2 would compute it from the material); with no `span_src` a miss aborts the sample (false).
bool Gta4NativeGraphicsSystem::LaneM20MemBuild(const void* lean_draw, const void* vs_object, const void* ps_object,
                                               uint64_t decl_hash, uint8_t mask_flags,
                                               const NativePipelineState* span_src, uint32_t win, uint32_t q,
                                               uint64_t& ns, uint64_t& clk) {
  LaneM20WorkerState& s = g_lane_m20_ws;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  const uint32_t gen = g_lane_registry_seen;
  const uint64_t t0 = QcpuNowNs();
  quest_lane::LaneMem m;
  m.win = win;
  m.q = uint16_t(q);
  const QuestLeanMaterial& material = *lean.material;
  const QuestLeanStreamSet& streams = *lean.streams;
  const NativeShader* vs = static_cast<const NativeShader*>(vs_object);
  const NativeShader* ps = static_cast<const NativeShader*>(ps_object);
  // Required streams (GetRequiredVertexStreams on the material's VS inputs and declaration), memoized per material.
  LaneM20Streams req;
  const quest_lane::LaneMatKey mkey{material.id, gen, 0};
  if (const LaneM20Streams* hit = g_lane_m20_stream_memo.Find(mkey)) [[likely]] {
    req = *hit;
  } else {
    req.ok = vs && material.declaration_resource ? 1u : 0u;
    if (req.ok) {
      for (const NativeVertexInput& input : vs->vertex_inputs) {
        for (const VertexElement& element : material.declaration_resource->elements) {
          if (ConvertVertexUsageToLocation(element.usage, element.usage_index) != input.location) continue;
          if (element.stream >= kVertexStreamCount) req.ok = 0;
          else req.mask |= 1u << element.stream;
          break;
        }
      }
    }
    if (!req.ok) req.mask = 0;
    g_lane_m20_stream_memo.Insert(mkey, req);
  }
  uint32_t stride = 0;
  if (req.ok && std::popcount(req.mask) == 1) {
    m.bits |= quest_lane::kMemStream1;
    const uint32_t stream = uint32_t(std::countr_zero(req.mask));
    m.stream = uint8_t(stream);
    const quest_r112::StreamValues sv = QuestLeanStreamAt(streams, stream);
    stride = sv.stride;
    m.stride = stride;
    m.vb_offset = sv.offset;
  }
  m.start = lean.args[2];
  m.count = lean.args[3];
  m.base_vertex = int32_t(lean.args[1]);
  if (lean.args[0] == uint32_t(xenos::PrimitiveType::kTriangleList) && !lean.args[4] && m.count)
    m.bits |= quest_lane::kMemDrawOk;
  if (lean.vertex_constant_bytes >= NativeConstantUploadPrefix(vs, kVertexConstantsSize) &&
      lean.pixel_constant_bytes >= NativeConstantUploadPrefix(ps, kPixelConstantsSize))
    m.bits |= quest_lane::kMemConsts;
  const NativeFixedFunctionState& fixed = lean.fixed->state;
  if (s.vc_cvar) m.bits |= quest_lane::kMemVcCvar;
  if (NdAfVcOrderIndependent(fixed, m.count, s.vc_cvar, NativeBlendEnableMask(fixed.blend_controls, 0xFu)))
    m.bits |= quest_lane::kMemVcIndep;
  const NativeStencilMaskRefState front_ref = {fixed.stencil_reference, fixed.stencil_mask, fixed.stencil_write_mask};
  const NativeStencilMaskRefState back_ref = {fixed.back_stencil_reference, fixed.back_stencil_mask,
                                              fixed.back_stencil_write_mask};
  const NativeStencilMaskRefSelection sel =
      SelectNativeStencilMaskRef(fixed.two_sided_stencil != 0, s.sep, fixed.cull_mode, front_ref, back_ref);
  if (!fixed.stencil_enable || sel.representable) m.bits |= quest_lane::kMemStencilRep;
  const NativeStencilMaskRefState& back = sel.use_separate_faces ? sel.back : sel.front;
  const uint32_t st[6] = {sel.front.reference, sel.front.compare_mask, sel.front.write_mask,
                          back.reference,      back.compare_mask,      back.write_mask};
  for (int k = 0; k < 6; ++k) m.stencil[k] = uint8_t(st[k]);
  uint32_t sh_off = 0, sh_span = 0;
  if (m.bits & quest_lane::kMemStream1) {
    const LaneM20SpanKey key{vs ? vs->hash : 0, decl_hash, stride, m.stream};
    LaneM20Span sp;
    if (const LaneM20Span* hit = g_lane_m20_span_memo.Find(key)) [[likely]] {
      sp = *hit;
    } else {
      if (!span_src) return false;
      sp.compact = NdAfShSpanCompute(*span_src, m.stream, sp.off, sp.span);
      g_lane_m20_span_memo.Insert(key, sp);
    }
    if (sp.compact) {
      sh_off = sp.off;
      sh_span = sp.span;
    }
  }
  m.sh_off = sh_off;
  if (NdRec1Fits(st, stride, sh_off, sh_span)) m.bits |= quest_lane::kMemFit;
  if (lean.lighting->lighting.role != LightPassRole::kNone || lean.lighting->light_trace_id ||
      (ps && ps->water_surface))
    m.bits |= quest_lane::kMemIsoW;
  if (mask_flags & kNdMaskValid) m.bits |= quest_lane::kMemMasksFollow;
  m.used_texture_mask = material.used_texture_mask;
  m.streams = lean.streams;
  m.texset = lean.texset;
  s.probe_ring[s.probe_at++ & 63u] = m;
  const uint64_t t1 = QcpuNowNs();
  const uint64_t c0 = QcpuNowNs();
  const uint64_t c1 = QcpuNowNs();
  ns = t1 - t0;
  clk = c1 - c0;
  return true;
}

// The span loop, before QuestLeanExpandRecord of record `index` of `carrier`'s span (g_lane_m20_cold_arm): the cold
// LaneMem sample of that record. Only the material facts memo is read first (M2's gate 3 reads it before any build);
// a material the lane has not seen in the current registry generation, a registry change since, or a span memo miss
// gives no sample. The record's LaneM20Record keeps it if the record is a K-8 member.
void Gta4NativeGraphicsSystem::LaneM20ColdProbe(const NativeCommand& carrier, uint32_t index) {
  g_lane_m20_cold_arm = false;
  g_lane_m20_cold.valid = false;
  const QuestLeanSpan& span = carrier.quest_lean_span;
  QuestLeanArena& arena = QuestLeanArenas()[span.slot];
  const uint32_t record = span.first + index;
  const QuestLeanDraw& lean = arena.draws[record];
  if (lean.type != uint8_t(CommandType::kDrawIndexedPrimitive) || !lean.material || !lean.streams || !lean.fixed ||
      !lean.lighting || !lean.material->id)
    return;
  // (The memo's shader objects are alive only in the generation they were resolved in.)
  if (shader_registry_generation_.load(std::memory_order_relaxed) != g_lane_registry_seen) return;
  const quest_lane::LaneMatFacts* mf =
      g_lane_mat_memo.Find(quest_lane::LaneMatKey{lean.material->id, g_lane_registry_seen, 0});
  if (!mf) return;
  const uint8_t mask_flags = arena.nd_masks ? uint8_t(arena.nd_masks[record].flags) : uint8_t(0);
  uint64_t ns = 0, clk = 0;
  if (!LaneM20MemBuild(&lean, mf->vs, mf->ps, mf->decl_hash, mask_flags, nullptr, 0, 0, ns, clk)) return;
  g_lane_m20_cold.valid = true;
  g_lane_m20_cold.id = uint64_t(span.frame) << 32 | record;
  g_lane_m20_cold.ns = ns;
  g_lane_m20_cold.clk = clk;
}

// LaneCensusRecord (bit 1), per expanded lean record after the real writer's step: the would-be classifier.
void Gta4NativeGraphicsSystem::LaneM20Record(const NativeCommand& e) {
  using namespace quest_lane;
  const LaneCur& cur = g_lane_cur;
  LaneM20WorkerState& s = g_lane_m20_ws;
  LaneM20WorkerCounts& c = g_lane_m20_wc;
  const bool gate_timed = (s.gate_tick++ & 63u) == 0;
  const uint64_t g0 = gate_timed ? QcpuNowNs() : 0;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
  ++c.recs;
  const NativePipelineState* snap = e.pipeline_state.get();
  LaneM20Rec r;
  r.valid = true;
  r.id = cur.id;
  if (lean.targets && lean.fixed && lean.material) {
    r.targets_id = lean.targets->id;
    r.fixed_id = lean.fixed->id;
    r.material_id = lean.material->id;
  }
  const bool indexed = lean.type == uint8_t(CommandType::kDrawIndexedPrimitive);
  r.draw_word = LaneDrawWord(indexed ? lean.args[0] : lean.args[1], lean.streams && lean.streams->index_resource,
                             indexed && lean.args[4] != 0, !indexed);
  r.core = cur.core;
  r.have_core = cur.have_core;
  r.guard_ok = cur.guard_ok;
  r.snap = snap;
  if (snap) {
    r.vs = snap->vertex_shader_resource;
    r.ps = snap->pixel_shader_resource;
    r.decl = snap->vertex_declaration_resource.get();
  }
  r.vb = lean.vertex_booleans;
  r.pb = lean.pixel_booleans;
  r.device = lean.device;
  r.bool_rev = quest_lean_bool_revision_;
  r.phase = uint32_t(e.render_phase);
  r.phase_object = e.render_phase_object;
  // The real writer's placement (its stamp on the expansion; M1: the record-made step equals it).
  const bool placed = e.nd_cmd.window_offset != UINT32_MAX;
  const uint32_t win = e.nd_cmd.window_offset, q = e.nd_cmd.record_k;
  r.placed = placed;
  r.win = win;
  r.q = q;
  // Nothing retained since record - 1: its expansion is the assembly's last command.
  const bool have_back = pipelined_recording_ && !assembly_frame_.empty();
  const bool chain = have_back && cur.record != 0 && assembly_frame_.back().quest_lean_record == cur.id;
  // Gates 1-3 (the record alone).
  uint8_t common = kAdmOk;
  constexpr uint32_t kMatOut = kMatVsOnly | kMatPlanRole | kMatWater | kMatVsTex | kMatPs41 | kMatLaContrib |
                               kMatTemporal | kMatLightRole;
  if (!s.frame_ok || !pipelined_recording_ || c1w_carry_.pending) common = kAdmFrame;
  else if (!indexed || (lean.info & (kQuestLeanInfoAudited | kQuestLeanInfoCompareRefs | kQuestLeanInfoTransient)) ||
           !lean.streams || lean.streams->volatile_set)
    common = kAdmRec;
  else if (cur.topt || !(lean.info & kQuestLeanInfoRingConstants) || !lean.targets || !lean.fixed || !lean.material ||
           !lean.texset || !lean.lighting || !cur.have_mat || !snap)
    common = kAdmPre;
  else if (cur.mat.flags & kMatOut) common = kAdmMat;
  else if (lean.lighting->lighting.role != LightPassRole::kNone || lean.lighting->light_trace_id) common = kAdmIso;
  // A would-be member a render phase marker cut off: past gates 1-3, placed right after a marker, the previous record
  // (before the marker) of the same (targets, material, fixed).
  if (placed && common == kAdmOk && have_back && assembly_frame_.back().type == CommandType::kRenderPhaseMarker &&
      s.prev.valid && s.prev.id + 1 == r.id && s.prev.targets_id == r.targets_id &&
      s.prev.material_id == r.material_id && s.prev.fixed_id == r.fixed_id)
    ++c.markers_after;
  // Gates 5 (the delta = the record), 6 (the record part) and 7, computed once when a head is compared.
  int delta_rec = -1, dyntex = -1;
  uint64_t tex_mask = 0;
  const auto delta_record_ok = [&]() {
    if (delta_rec < 0) {
      bool ok = true;
      for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
        if (stage.stage >= kTextureStageCount) continue;
        tex_mask |= uint64_t(1) << stage.stage;
        ok = ok && snap->textures[stage.stage] == stage.state_handle;
      }
      for (uint32_t m = cur.mat.required_streams; ok && m; m &= m - 1) {
        const uint32_t stream = uint32_t(std::countr_zero(m));
        if (stream >= kVertexStreamCount) break;
        const auto& b = snap->vertex_streams[stream];
        const quest_r112::StreamValues v = QuestLeanStreamAt(*lean.streams, stream);
        ok = b.buffer == v.state_handle && b.offset == v.offset && b.stride == v.stride &&
             b.stride_words == v.stride_words;
      }
      ok = ok && snap->index_buffer == lean.streams->index_state_handle;
      delta_rec = ok ? 1 : 0;
    }
    return delta_rec == 1;
  };
  const bool phase_rec_ok =
      (uint32_t(e.render_phase) & 0xFu) == (lean.phase_flags & 0xFu) && e.render_phase_object == lean.render_phase_object;
  const auto dyntex_ok = [&]() {
    if (dyntex < 0) {
      bool ok = true;
      for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
        if (stage.stage >= kTextureStageCount) continue;
        const NativeTextureResource* t = e.textures[stage.stage].get();
        if (t && (t->origin != NativeTextureOrigin::kGuestSnapshot || t->gpu_produced || t->packed_depth_source)) {
          ok = false;
          break;
        }
      }
      dyntex = ok ? 1 : 0;
    }
    return dyntex == 1;
  };
  // Gates 4-7 against a head.
  const auto head_gates = [&](const LaneM20Rec& h) -> uint8_t {
    if (h.targets_id != r.targets_id || h.fixed_id != r.fixed_id || h.material_id != r.material_id ||
        h.draw_word != r.draw_word)
      return kAdmHead;
    if (!h.snap || h.vs != r.vs || h.ps != r.ps || h.decl != r.decl) return kAdmObj;
    if (!r.have_core || !h.have_core || !r.guard_ok || !h.guard_ok || !LaneCoreSame(r.core, h.core)) return kAdmCore;
    if (h.vb != r.vb || h.pb != r.pb || h.device != r.device || h.bool_rev != r.bool_rev) return kAdmBool;
    if (!delta_record_ok()) return kAdmSetDelta;
    if (h.snap != r.snap &&
        !LaneSetDeltaSame(*snap, *static_cast<const NativePipelineState*>(h.snap), tex_mask, cur.mat.required_streams))
      return kAdmSetDelta;
    if (!phase_rec_ok || h.phase != r.phase || h.phase_object != r.phase_object) return kAdmPhase;
    if (!dyntex_ok()) return kAdmDyntex;
    return kAdmOk;
  };
  // One world: the head the record would join, gates 4-9, the tail.
  const auto step = [&](LaneM20World& w, bool use_cover) -> uint8_t {
    LaneWouldIn in;
    in.fail = common;
    in.placed = placed;
    in.head = LaneStepHead(placed, win, q, s.prev.valid && s.prev.placed, s.prev.win, s.prev.q);
    in.win = win;
    in.q = q;
    in.record = cur.record;
    const LaneM20Rec* h = nullptr;
    if (in.fail == kAdmOk) {
      if (w.tail.open) h = chain ? &w.head : nullptr;
      else if (chain && !w.prev_member && s.prev.valid && s.prev.id + 1 == r.id) h = &s.prev;
      in.fail = h ? head_gates(*h) : uint8_t(kAdmHead);
    }
    if (in.fail == kAdmOk && !w.tail.open && use_cover) {
      const LaneCover::Ask ask = g_lane_cover.AskKey(LaneM20CoverKeyOf(h->targets_id, h->material_id, h->fixed_id),
                                                     cur.frame, kLaneCoverHorizon);
      in.cover = ask == LaneCover::kAskHit;
      ++(ask == LaneCover::kAskHit ? c.cover_hit : ask == LaneCover::kAskNo ? c.cover_miss : c.cover_absent);
    }
    const bool was_open = w.tail.open;
    const uint8_t why = LaneWouldStep(w.tail, in, use_cover);
    w.prev_member = why == kAdmOk;
    if (why == kAdmOk && !was_open) w.head = *h;
    return why;
  };
  const uint8_t why8 = step(s.k8, true);
  if (gate_timed) [[unlikely]] {
    const uint64_t g1 = QcpuNowNs();
    const uint64_t c0 = QcpuNowNs();
    const uint64_t c1 = QcpuNowNs();
    const size_t bin = why8 == kAdmOk ? 0 : 1;
    c.gate_ns[bin] += g1 - g0;
    ++c.gate_n[bin];
    c.gate_clk_ns += c1 - c0;
  }
  const uint8_t why0 = step(s.k0, false);
  ++c.adm[why8 < kAdmCount ? why8 : 0];
  if (why0 == kAdmOk) {
    ++c.would_k0;
    if (s.k0.tail.n == 1) ++c.tails_k0;
  }
  if (why8 == kAdmOk) {
    if (s.k8.tail.n == 1) {
      ++c.tails;
      s.k8.tagged = g_lane_m20_asm.on && g_lane_m20_asm.OpenTail(cur.frame, cur.record - 1);
    }
    if (s.k8.tagged) s.k8.tagged = g_lane_m20_asm.AddMember(cur.frame, cur.record);
    uint64_t ns = 0, clk = 0;
    if ((s.probe_tick++ & 63u) == 0 &&
        LaneM20MemBuild(cur.lean, cur.mat.vs, cur.mat.ps, cur.mat.decl_hash, cur.rec_mask_flags, snap, win, q, ns,
                        clk)) [[unlikely]] {
      c.mem_ns += ns;
      c.clk_ns += clk;
      ++c.mem_n;
    }
  } else {
    s.k8.tagged = false;
  }
  // The cold sample (taken before this record's expansion) counts only for a K-8 member.
  if (g_lane_m20_cold.valid) [[unlikely]] {
    g_lane_m20_cold.valid = false;
    if (g_lane_m20_cold.id == cur.id && why8 == kAdmOk) {
      c.cold_ns += g_lane_m20_cold.ns;
      c.cold_clk_ns += g_lane_m20_cold.clk;
      ++c.cold_n;
    } else {
      ++c.cold_skip;
    }
  }
  if (why8 == kAdmOk && (s.cold_tick++ & 63u) == 0) [[unlikely]] g_lane_m20_cold_arm = true;
  s.prev = r;
}

// ---------------------------------------------------------------- recorder --
// LaneRecorderLatch (RecordNativeFrame, first thing): the frame's census tails are on.
void Gta4NativeGraphicsSystem::LaneM20RecorderLatch() { lane_m20_r_ = g_lane_m20_frm.on; }

// RecordNativeFrame after NdR3PlanFrame (lane_m20_r_): the record-time frame-off reasons (section 2: on such a frame
// M2 sends every tail late at its head). The GPU profile capture is not visible here (diagnostic only).
void Gta4NativeGraphicsSystem::LaneM20RecorderFrame() {
  const uint32_t attribution = REXCVAR_GET(gta4_native_debug_gpu_attribution);
  g_lane_m20_frm.frameoff = nd_census_frame_ || nd_gc_frame_ || g_quest_debug_draw.drop_active || nd_stats_frame_ ||
                            g_nd_r3.old_path || native_descriptor_backend_ != NativeDescriptorBackend::kIndexed ||
                            (attribution && attribution != 1);
}

// NdAfLiveDraw with no run open (lane_m20_r_): a head reached the live hook.
void Gta4NativeGraphicsSystem::LaneM20LiveHead(const NativeCommand& head) {
  quest_lane::LaneM20Slot* s = g_lane_m20_frm.At(head.quest_lean_record);
  if (s && s->tag == quest_lane::kRecHead)
    if (quest_lane::LaneM20Tail* t = g_lane_m20_frm.TailOf(*s)) t->flags |= quest_lane::kTailHook;
}

// NdAfLiveDraw after NdAfLiveAccept of a predicted head (lane_m20_r_): a run opened (`cut` false) or not; a G-buffer
// head's accept cut is a key-level coverage stop.
void Gta4NativeGraphicsSystem::LaneM20LiveOpen(const NativeCommand& head, bool cut, bool gbuf) {
  if (cut && gbuf && head.quest_draw_key.material) {
    LaneM20CoverNote(g_lane_cover.Publish(
        LaneM20CoverKeyOf(head.quest_draw_key.targets, head.quest_draw_key.material, head.quest_draw_key.fixed),
        uint32_t(head.quest_lean_record >> 32), -2));
    LaneBump(g_lane_m20_rx[kR20PubWhy0 + kR20PubCut]);
  }
  if (cut) return;
  quest_lane::LaneM20Slot* s = g_lane_m20_frm.At(head.quest_lean_record);
  if (s && s->tag == quest_lane::kRecHead)
    if (quest_lane::LaneM20Tail* t = g_lane_m20_frm.TailOf(*s)) t->flags |= quest_lane::kTailOpen;
}

// NdAfHeadIssue's gate refused the head (lane_m20_r_).
void Gta4NativeGraphicsSystem::LaneM20HeadGated(const NativeCommand& head) {
  quest_lane::LaneM20Slot* s = g_lane_m20_frm.At(head.quest_lean_record);
  if (s && s->tag == quest_lane::kRecHead)
    if (quest_lane::LaneM20Tail* t = g_lane_m20_frm.TailOf(*s)) t->flags |= quest_lane::kTailGated;
}

// NdAfHeadIssue after the walk (lane_m20_r_): the tail members' outcomes, then the coverage update of a G-buffer walk
// (a full walk that stopped inside the head's would-be tail is a key-level stop for M2: LaneCoverDeltaOfWalk).
void Gta4NativeGraphicsSystem::LaneM20HeadWalk(const NativeCommand& head, size_t head_index, const size_t* indices,
                                               uint32_t proven, uint8_t why, bool gbuf) {
  bool tail_stop = false;
  quest_lane::LaneM20Slot* s = g_lane_m20_frm.At(head.quest_lean_record);
  if (s && s->tag == quest_lane::kRecHead)
    if (quest_lane::LaneM20Tail* t = g_lane_m20_frm.TailOf(*s))
      tail_stop = quest_lane::LaneM20MarkWalk(g_lane_m20_frm, *t, head_index, indices, proven, why);
  if (gbuf && head.quest_draw_key.material) {
    LaneM20CoverNote(g_lane_cover.Publish(
        LaneM20CoverKeyOf(head.quest_draw_key.targets, head.quest_draw_key.material, head.quest_draw_key.fixed),
        uint32_t(head.quest_lean_record >> 32), quest_lane::LaneCoverDeltaOfWalk(why, tail_stop)));
    const uint32_t slot = why == quest_lane::kLaneHwOk && tail_stop ? kR20PubTailStop
                          : why < quest_lane::kLaneHwWhyCount       ? uint32_t(why)
                                                                     : kR20PubCut;
    LaneBump(g_lane_m20_rx[kR20PubWhy0 + slot]);
  }
}

// NdAfHeadSkip (LaneNoteHeadSkip, lane_m20_r_): a member today's head walk served.
void Gta4NativeGraphicsSystem::LaneM20Served(const NativeCommand& member) {
  quest_lane::LaneM20Slot* s = g_lane_m20_frm.At(member.quest_lean_record);
  if (s && s->tag == quest_lane::kRecMember) s->out |= quest_lane::kOutServed;
}

// ClearNativeFrameCommands (the frame's census tails on): the frame's tally, then its tails go.
void Gta4NativeGraphicsSystem::LaneM20FrameEnd() {
  quest_lane::LaneM20Tally t;
  quest_lane::LaneM20TallyFrame(g_lane_m20_frm, t);
  for (uint32_t i = 0; i < quest_lane::kT20Count; ++i)
    if (t.v[i]) LaneBump(g_lane_m20_r[i], t.v[i]);
  g_lane_m20_frm.Clear();
  g_lane_m20_frm.on = false;
  lane_m20_r_ = false;
}
