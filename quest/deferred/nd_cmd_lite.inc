// B: renderer glue of NdCmdLite, part 1 - cvars, the frame records' state machine, the recorder's frame
// acceptance and the GTA4ND line. Included by graphics_system.cpp inside rex::graphics::gta4_native right after
// deferred/nd_cmd_lite.h and before nd_r3_plan.inc (its consumers read nd_lite_view_ / g_nd_lite_*). Part 2
// (nd_cmd_lite_fill.inc, after nd_fog.inc): the worker's record fill (it uses the D1 / D3 fixed-state
// predicates) and the self-check (it uses every full builder). Pure part, record layout and the exactness
// argument: nd_cmd_lite.h.
//
// gta4_quest_nd_lite (hot reload; default 0 = byte-identical: the worker never latches, one predictable branch
// per retained command and per plan):
//   1  the plans read the records: NdFogPlanPrepare (NdLiteGmAccess instead of NdGmBuildCmds), NdR3PlanPrepare
//      (first_ps41), NdR3ChainPlanFrame (NdR3ChainAccess::at, the resolve / handoff loops over the hint
//      lists), NdR4PlanPrepare (is_ps41 by first_ps41_vs20, Build by the record);
//   2  (with 1: value 3) B4-W: with the fog latched the worker runs NdGmFindRoles / NdFogNextWrite over the
//      closed frame's records (inside its Present wait) and the fog plan takes those roles. 2 alone = off.
//   The worker latches at the swap that starts a new assembly: gta4_quest_nd_lite bit 1 and gta4_quest_nd_fog /
//   gta4_quest_nd_gmem_probe 0x600 / gta4_quest_nd_chain / gta4_quest_nd_ps41 not 0. The recorder takes a frame
//   only when it is on, closed (Present), not bad, its pointer array equals the walk's (texture_commands under
//   use_assembled_counts: no temporal prefilters), the plan is not a restart (cached backend) and no self-check
//   mismatch is being sat out; otherwise the old builders run (fb[...] counters).
// gta4_quest_nd_lite_check N (0 off): every N-th accepted frame, after the plans and before the walk
//   (nd_cmd_lite_fill.inc NdLiteCheck): every record against NdGmBuildOne / NdR3ChainAccess::Of / NdR4BuildOne /
//   R4's is_ps41 field by field, the hints against full scans, B4-W's roles, and the plan results against the
//   templates re-run over the old accesses (fog roles + decision, chain pay b/d/e + e_first + D2's window +
//   D3's handoff plan, R4's plan). A mismatch: bad (rec / hint / plan), the first 16 lines logged, lite
//   distrusted for 150 frames. Costs CPU: never with fps A/B.
// gta4_quest_nd_lite_check_neg K (0 off; 1 rotate, 2..5 one control: g823 / ps41 / key / flags): on a check
//   frame one field of a COPY of the view is corrupted (nd_cmd_lite.h NdLiteNegApply); the check must flag the
//   record, and the plan for g823 (the fog's roles) and ps41 (R4's plan). neg=caught/runs (rec) plan=c/r.
// gta4_quest_nd_hooks (bits; hot reload, latched per frame at PrepareFrameTextures; default 0): B1, exact
//   cheaper forms of per-draw hooks: 1 F1-D (the fog hook by pointer), 2 D2-2a (ps41 pointer before the D1
//   hook's flags), 4 D2-2b (NdR3ChainDue's prefilter while D3 is idle), 8 D2-3 (the d2 / d4 plan log keyed by
//   the window's shape, after 4 lines at most 1 per 150 plans).
//
// Threads: the worker owns g_nd_lite_wk (the assembly frame and its key table); g_nd_lite_frm follows
// current_frame_ (swapped by the worker only while the recorder is idle - SwapAssemblyFrame -, read by the
// recorder after the frame job's hand-over under frame_recorder_mutex_, cleared with the frame); g_nd_lite_rec
// is the recorder's (or the worker's on a foreign frame recorded at a TextureLock: such a frame is partial,
// never accepted).
//
// Logcat GTA4ND every 150 frames while gta4_quest_nd_lite or the check is on:
//   nd-lite frames= valid= fb[off cnt tmp rst ovf part mis distrust]= recs= keys= gens= wk_ns/rec= cmd_fb=
//     roles_w= check= chk_us= bad=rec,hint,plan pcmp[rw fog chain d2 d3 r4]= (plan comparisons that ran: the
//     live results B4-W / fog / chain / D2 / D3 / R4 were there to compare) neg=caught/runs plan=caught/runs
//     na= hooks=

REXCVAR_DEFINE_UINT32(gta4_quest_nd_lite, 3,  // default 3
                      "GTA IV/Graphics/Native Renderer",
                      "B NdCmdLite (bits): 1 the plans (fog, D1, chain, R4) read the worker's per-command "
                      "records instead of the commands, 2 (with 1) B4-W the worker computes the fog's roles "
                      "(2 alone = off). 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_lite_check, 0, "GTA IV/Graphics/Native Renderer",
                      "B NdCmdLite self-check: every N-th accepted frame the records, hints and plan results "
                      "against the full builders (costs CPU). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_lite_check_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "B NdCmdLite negative control on check frames: 1 rotate, 2 g823, 3 ps41, 4 key, 5 flags "
                      "(a copy of the view; the check must flag it). 0 = off")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_hooks, 15,  // default 15
                      "GTA IV/Graphics/Native Renderer",
                      "B1 exact cheaper per-draw hooks (bits): 1 fog by pointer, 2 ps41 pointer first, 4 "
                      "NdR3ChainDue prefilter while D3 is idle, 8 d2/d4 plan log by window shape + rate limit. 0 = off")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(kTextureStageCount <= 32, "NdCmdLite: tex_mask is 32 bits");
static_assert(kRenderTargetCount == 4, "NdCmdLite: 4 colour key slots");
static_assert(kNdGmPs41 == kNdPs41Hash && kNdR4Ps41 == kNdPs41Hash, "NdCmdLite: one ps41 hash");
static_assert(uint32_t(CommandType::kDepthSurfaceHandoff) < 256, "NdCmdLite: type is a byte");
static_assert(kNdR3ResolveClearDepth == kNdR4ResolveClearDepth && kNdR3ResolveClearColor == kNdR4ResolveClearColor);

namespace {
// ---- worker (RenderWorkerMain) --------------------------------------------------------------------------------
struct alignas(64) NdLiteWorkerState {
  NdLiteFrame asm_frame;  // records of assembly_frame_ (index i = assembly_frame_[i]); .on = latched
  NdLitePacker packer;    // keys of asm_frame (reset at every swap)
  uint64_t n = 0;         // records written (every 64th is timed)
};
NdLiteWorkerState g_nd_lite_wk;

// ---- the frame (follows current_frame_) ---------------------------------------------------------------------
NdLiteFrame g_nd_lite_frm;

// ---- recorder -------------------------------------------------------------------------------------------------
constexpr uint32_t kNdLiteLogFrames = 150;
constexpr uint32_t kNdLiteDistrustFrames = 150;
constexpr uint32_t kNdLiteLogMax = 16;
struct NdLiteWindow {
  uint64_t frames = 0, valid = 0;
  std::array<uint64_t, kNdLiteFbCount> fb{};
  uint64_t recs = 0, keys = 0, gens = 0, wk_ns = 0, wk_timed = 0, cmd_fb = 0, roles_w = 0;
  uint64_t check = 0, chk_ns = 0;
  uint64_t bad_rec = 0, bad_hint = 0, bad_plan = 0;
  uint64_t neg_runs = 0, neg_caught = 0, neg_plan_runs = 0, neg_plan_caught = 0, neg_na = 0;
  // Plan comparisons that ran (a wrong live marker would leave bad=..,..,0 with nothing compared).
  uint64_t pcmp_rw = 0, pcmp_fog = 0, pcmp_chain = 0, pcmp_d2 = 0, pcmp_d3 = 0, pcmp_r4 = 0;
};
struct NdLiteRecState {
  NdLiteView view;        // the accepted frame's view (nd_lite_view_ points here while the plans run)
  NdLiteWindow w;
  uint32_t distrust = 0;  // frames left without lite after a self-check mismatch
  uint32_t chk_ctr = 0, neg_ctr = 0;
  uint32_t logged = 0, last_cv = 0, last_chk = 0;
  // The last NdLitePlanBegin's acceptance (kNdLiteFbCount: the plans read the view; else the fallback reason): the
  // recorder's carrier walk counts G carriers of a frame the plans saw through the old builders (c1g lite_fb). A store
  // per frame, read only with bit 16384.
  uint8_t frame_why = 0;
  // Self-check scratch (nd_cmd_lite_fill.inc).
  std::vector<NdGmCmd> gm;
  std::vector<NdR4Cmd> r4;
  std::vector<uint8_t> r4_have;
};
NdLiteRecState g_nd_lite_rec;
// nd_fog.inc NdFogPlanPrepare took B4-W's roles this frame.
inline void NdLiteNoteRolesW() { ++g_nd_lite_rec.w.roles_w; }
}  // namespace

// retain_assembled, pipelined branch (worker; asm_frame.on latched): nd_cmd_lite_fill.inc NdLiteWorkerWrite.
// SwapAssemblyFrame: nd_cmd_lite_fill.inc NdLiteSwap (it reads the consumers' cvars, defined after this file).

// Present (worker), before the hand-over wait: the assembly is complete. B4-W runs here, inside the worker's
// wait for the recorder.
void Gta4NativeGraphicsSystem::NdLiteWorkerClose() {
  NdLiteFrame& f = g_nd_lite_wk.asm_frame;
  if (!f.on) return;
  f.closed = true;
  if (f.fog_w && !f.bad) NdLiteWorkerRoles(f);
}

// ClearNativeFrameCommands: the frame's records go with it.
void Gta4NativeGraphicsSystem::NdLiteClear() {
  if (g_nd_lite_frm.on || !g_nd_lite_frm.recs.empty()) [[unlikely]] g_nd_lite_frm.Clear();
  nd_lite_view_ = nullptr;
  nd_rec1_view_ = nullptr;  // nd_rec1.inc: its records go with the frame
  nd_rec1_check_frame_ = false;
}

void Gta4NativeGraphicsSystem::NdLiteLog() {
  NdLiteWindow& w = g_nd_lite_rec.w;
  if (!w.frames) return;
  std::string fb;
  for (uint32_t k = 0; k < kNdLiteFbCount; ++k) fb += (k ? "," : "") + std::to_string(w.fb[k]);
  const double v = w.valid ? double(w.valid) : 1.0;
  NdLog(fmt::format(
      "nd-lite frames={} valid={} fb[off cnt tmp rst ovf part mis distrust]={} recs={:.0f} keys={:.0f} "
      "gens={:.0f} wk_ns/rec={:.1f} cmd_fb={} roles_w={} check={} chk_us={:.0f} bad={},{},{} "
      "pcmp[rw fog chain d2 d3 r4]={},{},{},{},{},{} neg={}/{} plan={}/{} na={} hooks={} lite={} distrust={}",
      w.frames, w.valid, fb, w.recs / v, w.keys / v, w.gens / v,
      w.wk_timed ? double(w.wk_ns) / double(w.wk_timed) : 0.0, w.cmd_fb, w.roles_w, w.check,
      w.check ? double(w.chk_ns) / 1000.0 / double(w.check) : 0.0, w.bad_rec, w.bad_hint, w.bad_plan,
      w.pcmp_rw, w.pcmp_fog, w.pcmp_chain, w.pcmp_d2, w.pcmp_d3, w.pcmp_r4, w.neg_caught, w.neg_runs, w.neg_plan_caught, w.neg_plan_runs, w.neg_na, nd_hooks_,
      REXCVAR_GET(gta4_quest_nd_lite), g_nd_lite_rec.distrust));
  w = NdLiteWindow{};
}

// PrepareFrameTextures, right before the plans (NdR3PlanPrepare): latches gta4_quest_nd_hooks and accepts
// this frame's records for the plans (nd_lite_view_) or counts why not.
void Gta4NativeGraphicsSystem::NdLitePlanBegin(const std::vector<NativeCommand*>& commands,
                                               bool use_assembled_counts, uint32_t submitted_frame) {
  nd_hooks_ = REXCVAR_GET(gta4_quest_nd_hooks) & kNdHooksKnown;
  nd_lite_view_ = nullptr;
  NdRec1RecLatch();  // nd_rec1.inc: cmd_touch latch, the record view reset
  const uint32_t cv = REXCVAR_GET(gta4_quest_nd_lite);
  NdLiteFrame& f = g_nd_lite_frm;
  NdLiteRecState& rs = g_nd_lite_rec;
  if (!(cv & kNdLiteRead) && !f.on) [[likely]] {  // (2 alone = off: the worker does not latch either)
    rs.frame_why = kNdLiteFbOff;
    if (rs.w.frames) NdLiteLog();  // (the last window after switching off)
    return;
  }
  NdLiteWindow& w = rs.w;
  ++w.frames;
  uint32_t why = kNdLiteFbCount;
  if (!(cv & kNdLiteRead) || !f.on) why = kNdLiteFbOff;
  else if (!use_assembled_counts) why = kNdLiteFbTmp;
  else if (f.plan_frame == submitted_frame) why = kNdLiteFbRst;
  else if (f.bad) why = kNdLiteFbOvf;
  else if (!f.closed) why = kNdLiteFbPart;
  else if (f.recs.size() != commands.size() || f.ptrs.size() != commands.size()) why = kNdLiteFbCnt;
  else if (!commands.empty() &&
           std::memcmp(f.ptrs.data(), commands.data(), commands.size() * sizeof(void*)) != 0)
    why = kNdLiteFbMis;
  else if (rs.distrust) why = kNdLiteFbDistrust;
  rs.frame_why = uint8_t(why);
  if (f.on && f.plan_frame != submitted_frame) {
    // (the frame's first plan: its worker cost, once)
    w.wk_ns += f.wk_ns;
    w.wk_timed += f.wk_timed;
    f.plan_frame = submitted_frame;
  }
  if (rs.distrust) --rs.distrust;
  // nd_rec1.inc: the record line's view (the lite rules but the plans' distrust; it lives until NdEndFrame).
  if (f.rec1) [[unlikely]] NdRec1Accept(f, why == kNdLiteFbDistrust ? kNdLiteFbCount : why, submitted_frame);
  if (why != kNdLiteFbCount) {
    ++w.fb[why];
  } else {
    ++w.valid;
    w.recs += f.recs.size();
    w.keys += f.keys.size();
    w.gens += f.gens.size();
    rs.view = NdLiteView{};
    rs.view.f = &f;
    const uint32_t chk = REXCVAR_GET(gta4_quest_nd_lite_check);
    rs.view.check = chk && ++rs.chk_ctr % chk == 0;
    nd_lite_view_ = &rs.view;
  }
  if (cv != rs.last_cv) rs.logged = 0;  // (a new setting logs its first mismatches again)
  rs.last_cv = cv;
  if (w.frames >= kNdLiteLogFrames) NdLiteLog();
}

// PrepareFrameTextures, after the plans (before the walk edits anything): the self-check on its frames, then
// the view ends (the walk and everything after it read the commands).
void Gta4NativeGraphicsSystem::NdLitePlanEnd(const std::vector<NativeCommand*>& commands,
                                             uint32_t submitted_frame) {
  if (nd_lite_view_ && nd_lite_view_->check) [[unlikely]] NdLiteCheck(commands, submitted_frame);
  if (nd_lite_view_) g_nd_lite_rec.w.cmd_fb += nd_lite_view_->cmd_fb;
  nd_lite_view_ = nullptr;
}
