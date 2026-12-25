// SDC SR1 step 2a (quest/sdc/sdc_memo.h; gta4_quest_sdc bits 2048 shadow / 4096 live / 8192 control): the renderer
// glue of the MEMBER PROOF MEMO. Included by graphics_system.cpp inside rex::graphics::gta4_native right before
// ndp/ndp_g_walk.inc (it reads the frame's native list and facts, the A-full run / block state, the record views and
// the due-list owners; NdAfHeadProveNative calls SdcMemoNative / SdcMemoAfter).
//
// WORKER: every G native of a tagged static record gets {item id, fingerprint} in a side list parallel to the frame's
// native list (SdcMemoWorkerPush at the two append sites of quest/ndp/ndp.inc; the list follows its frame through
// SdcMemoSwap / SdcMemoClear). The fingerprint covers what the record view is built from (NdpFillView) and the proof
// reads of it: the material, fixed state, targets and lighting interns' content hashes, each texset stage (fetch
// words, resource identity and generation), every vertex stream and the index buffer (identity, generation, offset,
// stride), the shader and declaration OBJECTS, the DIP arguments, the booleans, the texture signature and the
// record-list facts (V_ps and the record's register counts).
//
// RECORDER: SdcMemoNative runs where the proof would fill the native's view. Context = the walk's (head pipeline,
// record family, stream, ID binding, target signature, frame globals) mixed with the carrier's opener (the static
// words of its shared block). A hit needs, per frame: the binding source's page / copy / epoch against the head's and
// the active ones (NdAfHeadProve's own tests), the same page as the previous member, the opener's descriptor epochs
// (so the view's shared rest would equal the opener's: the static words are equal by the fingerprints, the view's
// boolean stamp is the opener's), no due at the carrier's index, a block for the entry's key and the window slot.
// Not rechecked on a hit: the vertex-cache flag of the key (a range that became ready after the learn keeps the
// unordered block: the same triangles of an order-independent draw) -- the periodic full proof relearns it.
//
// Off (no bit): sdc_memo_bits_ 0, NdAfHeadProveNative tests one member; the worker tests one exported load per G
// native of a walk configuration.

// (inside rex::graphics::gta4_native, as deferred/nd_af_runs_plan.h is included: SdcStepAlone extends its writer step)
#include "sdc/sdc_place.h"

namespace {
struct QuestSdcMemoState {
  quest_sdc_memo::Table table;
  quest_sdc_memo::Counts c;
  uint64_t t0 = 0;
  uint64_t globals = 0;       // this frame's globals signature
  uint64_t walk_ctx = 0;      // the open walk's context (0: the walk has none)
  size_t carrier = SIZE_MAX;  // the carrier whose context is cached
  uint64_t carrier_ctx = 0;   // 0: none
  uint32_t nc_rot = 0, tick = 0;
  uint64_t bad_logs = 0;
};
std::unique_ptr<QuestSdcMemoState> g_sdc_memo;
// The side list (worker: asm; recorder: frame), parallel to g_ndp_asm_draws / g_ndp_frame_draws by index.
std::vector<quest_sdc_memo::Src> g_sdc_memo_asm, g_sdc_memo_frame;
static_assert(size_t(kShaderTextureCount) <= quest_sdc_memo::kLod, "sdc memo: the LOD bias bits fit the entry");

// ---- SR1 step 2b: the solo issue (sdc_memo.h kModeSolo / kModeSoloLive) ----
// A shared block outside its L_sh registers (texture / sampler indices and LOD biases: a member reads those from its
// window record): the bytes the old body uploaded for the solo, kept by their hash.
struct QuestSdcSoloShared {
  uint64_t id = 0;
  std::array<uint8_t, sizeof(NativeSharedConstants)> bytes{};
};
// The solo between SdcSoloBefore and SdcSoloAfter (the old body's draw of it reads this in NdAfLiveDraw).
struct QuestSdcSoloCur {
  bool on = false, decided = false, seen = false, learn = false;
  uint8_t why = quest_sdc_memo::kSwOff;
  uint64_t item = 0, fp = 0, ctx = 0, v_ps = 0;
  uint32_t window = UINT32_MAX, regs = 0, ps_off = 0;
  quest_sdc_memo::HeadOut out;  // the decision
  uint64_t t0 = 0;
};
// Step 6 (kModeRun): a native head's run as its member-by-member proof left it.
struct QuestSdcRunMember {
  uint64_t item = 0, fp = 0;  // the member's item and fingerprint (compared exactly: the signature only finds)
  uint64_t key = 0;           // its geometry key (blk.keys[j] when learned)
  uint64_t block = 0;
  uint32_t j = 0, ibase = 0, icount = 0, vbase = 0, vcount = 0;
  std::array<uint32_t, 6> stencil{};
  std::array<uint32_t, quest_sdc_memo::kLod> lod{};
  const void* ps = nullptr;
};
struct QuestSdcRunEntry {
  uint64_t sig = 0, ctx = 0, head_fp = 0, evict_epoch = 0;
  uint64_t memo_epoch = 0;  // the proof memo's table epoch when learned: every member's item entry is still there
  uint32_t n = 0;
  bool all_depth_rw = false;
  std::vector<QuestSdcRunMember> m;
  std::vector<uint64_t> blocks;  // the distinct blocks of its members
};
struct QuestSdcRunLook {
  uint64_t sig = 0, ctx = 0, head_fp = 0;
  QuestSdcRunEntry* entry = nullptr;  // the entry of this signature (null: none)
  bool due = false;                   // a member's recheck is due this frame
};
constexpr size_t kQuestSdcRunEntries = 1024;
struct QuestSdcSoloState {
  std::vector<QuestSdcRunEntry> runs;
  std::vector<const void*> run_src;  // SdcRunServe's scratch: each member's binding source
  quest_sdc_memo::HeadTable table;
  quest_sdc_memo::SoloCounts c;
  uint64_t t0 = 0;
  std::vector<QuestSdcSoloShared> shared;  // (a few dozen: one per fixed state / target / boolean combination)
  QuestSdcSoloCur cur;
  uint32_t tick = 0;
  uint64_t bad_logs = 0;
};
std::unique_ptr<QuestSdcSoloState> g_sdc_solo;
constexpr size_t kQuestSdcSoloSharedMax = 256;
// Worker: the placement of the solo being appended (SdcSoloPlace -> SdcMemoWorkerPush) and the window counters.
struct QuestSdcSoloW {
  uint32_t window = UINT32_MAX, regs = 0;
  const NdDrawFacts* facts = nullptr;
  bool head = false;  // step 4: written by SdcHeadWrite (its window may get more records)
} g_sdc_solo_w;
std::atomic<uint64_t> g_sdc_solo_w_placed{0}, g_sdc_solo_w_nolist{0}, g_sdc_solo_w_full{0};
}  // namespace

// Worker, NdpRcSoloWrite (a solo native: an opener the worker keeps as a native of the open G group; nothing links to
// it): its record window -- quest/sdc/sdc_place.h SdcStepAlone on the real writer's cursor, the window written by the
// writer's own NdAfWriteWindow (prefix = its VS ring copy, record 0 = its c0..c11 and PS registers, header 1).
void Gta4NativeGraphicsSystem::SdcSoloPlace() {
  g_sdc_solo_w = {};
  if (!g_ndp_gdec_fresh || !nd_af_worker_) return;
  const auto& d = g_ndp_gdec.in.out;
  g_sdc_solo_w.facts = &d.facts;
  const uint32_t regs = d.facts.regs;
  if (!d.cur_ok || !d.list || !regs || d.list->size() != regs || !REXCVAR_GET(gta4_quest_nd_runs) ||
      !worker_ring_valid_.load(std::memory_order_acquire)) {
    g_sdc_solo_w_nolist.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  std::lock_guard ring_lock(worker_ring_mutex_);
  if (!nd_window_ring_.mapping) return;
  NdAfWorkerState& w = *nd_af_worker_;
  const bool lite = (g_nd_af_lean_w.load(std::memory_order_relaxed) & kNdAfLeanWLite) != 0;
  const NdAfWorkerPlace p = SdcStepAlone(w.win, worker_ring_serial_, regs);
  if (!p.placed) {
    g_sdc_solo_w_full.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint64_t base = NdAfRingSegmentBase(worker_ring_segment_ % kNdAfRingSegments);
  NdAfWriteWindow<kVertexConstantsSize, kPixelConstantsSize>(nd_window_ring_.mapping + base + p.start, p, lite,
                                                             *d.list, w.prev_vs, w.prev_ps, d.vsb, d.psb);
  g_sdc_solo_w.window = uint32_t(base + p.start);
  g_sdc_solo_w.regs = regs;
  g_sdc_solo_w_placed.fetch_add(1, std::memory_order_relaxed);
}

// Worker, NdpRcSoloWrite for a NATIVE HEAD (step 4, gta4_quest_sdc 524288): the record-made decision said "no link",
// and the peek says the next record links to this one. NdAfRecordWrite's protocol for it (the first-thing break, the
// serial reset, `seen` / afx, the lite list memo), with one difference -- the step: SdcStepAlone places it at once as
// slot 0 of a new window (the real step would leave it unplaced and place it one draw late, as slot 0 of the next
// draw's window: the same window bytes). Then the tail's commit: it IS the writer's previous draw, so the next
// record's decision links to it and the unchanged writer appends that record as slot 1. False: not placed (no list,
// the ring full) -- nothing of the writer moved but the counters; the caller breaks the chain as for a solo.
bool Gta4NativeGraphicsSystem::SdcHeadWrite() {
  g_sdc_solo_w = {};
  if (!g_ndp_gdec_fresh || !nd_af_worker_) return false;
  auto& d = g_ndp_gdec.in.out;
  g_sdc_solo_w.facts = &d.facts;
  const uint32_t regs = d.facts.regs;
  if (!d.cur_ok || !d.list || !regs || d.list->size() != regs || !REXCVAR_GET(gta4_quest_nd_runs) ||
      !worker_ring_valid_.load(std::memory_order_acquire)) {
    g_sdc_solo_w_nolist.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  NdAfCpuNoteWorkerThread();
  if (ndp_af_break_ && !ndp_af_mirror_) [[unlikely]] NdpAfLiveBreak();
  const uint32_t lean_bits = g_nd_af_lean_w.load(std::memory_order_relaxed);
  const bool lite = (lean_bits & kNdAfLeanWLite) != 0;
  const auto bump = [lite](std::atomic<uint64_t>& counter) {
    if (lite) NdAfBump(counter, 1);
    else counter.fetch_add(1, std::memory_order_relaxed);
  };
  std::lock_guard ring_lock(worker_ring_mutex_);
  if (!nd_window_ring_.mapping) return false;
  NdAfWorkerState& w = *nd_af_worker_;
  const uint32_t serial = worker_ring_serial_;
  // (the step first: an unplaced head leaves the writer exactly as a solo finds it)
  const NdAfWorkerPlace p = SdcStepAlone(w.win, serial, regs);
  if (!p.placed) {
    g_sdc_solo_w_full.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (w.prev_serial != serial) w.prev_ok = false;
  w.prev_serial = serial;
  bump(w.seen);
  if (d.facts.family & 4u) {
    bump(w.afx);
    if (!(lite && w.lite_list && w.lite_list_key == d.list_key)) {
      w.lite_list_key = d.list_key;
      w.lite_list = d.list;
    }
  }
  const uint64_t base = NdAfRingSegmentBase(worker_ring_segment_ % kNdAfRingSegments);
  NdAfWriteWindow<kVertexConstantsSize, kPixelConstantsSize>(nd_window_ring_.mapping + base + p.start, p, lite,
                                                             *d.list, w.prev_vs, w.prev_ps, d.vsb, d.psb);
  g_sdc_solo_w.window = uint32_t(base + p.start);
  g_sdc_solo_w.regs = regs;
  g_sdc_solo_w.head = true;
  g_sdc_solo_w_placed.fetch_add(1, std::memory_order_relaxed);
  // NdAfCommitTail's commit: this record is the writer's previous draw
  w.prev_ok = true;
  w.prev = d.facts;
  w.prev_vs = std::move(d.vsb);
  w.prev_ps = std::move(d.psb);
  w.prev_list = d.list;
  return true;
}

// Worker, right after a G native was appended to the assembly frame's native list: its side entry.
void Gta4NativeGraphicsSystem::SdcMemoWorkerPush(const quest_ndp::NdpDraw& d, const void* lean_record,
                                                 const void* declaration) {
  using quest_sdc_memo::Mix;
  g_sdc_memo_asm.resize(g_ndp_asm_draws.size());
  if (g_sdc_memo_asm.empty() || !lean_record) return;
  quest_sdc_memo::Src& out = g_sdc_memo_asm.back();
  out = {};
  if (d.slot >= kQuestLeanArenaSlots || d.record >= kQuestLeanArenaDraws) return;
  const QuestLeanArena& arena = QuestLeanArenas()[d.slot];
  if (arena.frame != d.lean_frame) return;
  // (0: no item id -- a dynamic object, an unsettled static command, or the memo runs without tags: keyed by its
  // fingerprint below)
  const uint64_t item = arena.sdc_item ? arena.sdc_item[d.record] : 0;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_record);
  if (!lean.material || !lean.fixed || !lean.targets || !lean.texset || !lean.streams || !lean.lighting) return;
  uint64_t h = Mix(0x5DC0, uint64_t(reinterpret_cast<uintptr_t>(d.vs)));
  h = Mix(h, uint64_t(reinterpret_cast<uintptr_t>(d.ps)));
  h = Mix(h, uint64_t(reinterpret_cast<uintptr_t>(declaration)));
  h = Mix(h, lean.material->hash);
  h = Mix(h, lean.fixed->state_hash);
  h = Mix(h, lean.fixed->captured_hash);
  h = Mix(h, lean.fixed->memo_signature);
  h = Mix(h, lean.targets->hash);
  h = Mix(h, lean.lighting->hash);
  h = Mix(h, uint64_t(lean.material->used_texture_mask) << 32 | lean.device);
  for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
    h = Mix(h, uint64_t(stage.stage) << 32 | stage.handle);
    h = Mix(h, stage.generation);
    h = Mix(h, uint64_t(stage.fetch[0]) << 32 | stage.fetch[1]);
    h = Mix(h, uint64_t(stage.fetch[2]) << 32 | stage.fetch[3]);
    h = Mix(h, uint64_t(stage.fetch[4]) << 32 | stage.fetch[5]);
  }
  for (uint32_t s = 0; s < kVertexStreamCount; ++s) {
    const quest_r112::StreamValues v = QuestLeanStreamAt(*lean.streams, s);
    h = Mix(h, uint64_t(v.handle) << 32 ^ v.generation);
    h = Mix(h, uint64_t(v.offset) << 32 | v.stride);
  }
  h = Mix(h, uint64_t(lean.streams->index_handle) << 32 ^ lean.streams->index_generation);
  h = Mix(h, uint64_t(d.start) << 32 | d.count);
  h = Mix(h, uint64_t(uint32_t(d.base_vertex)) << 32 | uint64_t(d.prim) << 16 |
                 (d.flags & (quest_ndp::kFlagIndexed | quest_ndp::kFlagRestart | quest_ndp::kFlagHashOn |
                             quest_ndp::kFlagVsTex | quest_ndp::kFlagTexBind)));
  h = Mix(h, uint64_t(d.restart_index) << 32 | d.origin_flags);
  h = Mix(h, uint64_t(d.vs_bool) << 32 | d.ps_bool);
  h = Mix(h, d.tex_sig);
  // (a solo has no facts side entry: its record-made decision's facts, SdcSoloPlace)
  const bool solo = (d.flags & quest_ndp::kFlagGSolo) != 0;
  const NdDrawFacts* const f =
      d.aux < g_ndp_asm_facts.size() ? &g_ndp_asm_facts[d.aux] : solo ? g_sdc_solo_w.facts : nullptr;
  if (f) {
    h = Mix(h, f->v_ps);
    h = Mix(h, uint64_t(f->l_ps) << 16 | uint64_t(f->l_sh) << 8 | f->regs);
    out.v_ps = f->v_ps;
  }
  out.fp = h | 1u;
  out.item = item ? item : quest_sdc_memo::KeyOfFp(out.fp);
  if (solo) {
    out.window = g_sdc_solo_w.window;
    out.regs = g_sdc_solo_w.regs | (g_sdc_solo_w.head ? quest_sdc_memo::kSrcHead : 0u);
    g_sdc_solo_w = {};
  }
}

// SwapAssemblyFrame / ClearNativeFrameCommands (next to NdpLiveSwap / NdpLiveClear): the side list follows its frame.
void Gta4NativeGraphicsSystem::SdcMemoSwap() {
  g_sdc_memo_frame.swap(g_sdc_memo_asm);
  g_sdc_memo_asm.clear();
}
void Gta4NativeGraphicsSystem::SdcMemoClear() { g_sdc_memo_frame.clear(); }

// RecordNativeFrame, with the walk latch: this frame's memo latch, the globals signature and the window line.
void Gta4NativeGraphicsSystem::SdcMemoFrameLatch() {
  using namespace quest_sdc_memo;
  const uint32_t all = quest_xr::SdcItemBits();
  const uint32_t bits = all & kModeAny;
  const uint32_t solo = all & (kModeSoloAny | kModeGfastS1);
  if (!bits && !solo && !g_sdc_memo) [[likely]] {
    sdc_memo_bits_ = sdc_solo_bits_ = 0;
    return;
  }
  if (!g_sdc_memo) g_sdc_memo = std::make_unique<QuestSdcMemoState>();
  QuestSdcMemoState& s = *g_sdc_memo;
  if (bits != sdc_memo_bits_) s.table.Clear();  // (a mode change starts over: no entry of another mode is served)
  sdc_memo_bits_ = bits;
  const uint64_t now = QcpuNowNs();
  // SR1 step 2b: the solo issue's latch and its window line
  if (solo & kModeSoloAny) {
    if (!g_sdc_solo) g_sdc_solo = std::make_unique<QuestSdcSoloState>();
    QuestSdcSoloState& z = *g_sdc_solo;
    if ((solo ^ sdc_solo_bits_) & kModeSoloAny) z.table.Clear();
    if (!z.t0) z.t0 = now;
    if (now - z.t0 >= 5'000'000'000ull) {
      const uint64_t placed = g_sdc_solo_w_placed.exchange(0, std::memory_order_relaxed);
      const uint64_t nolist = g_sdc_solo_w_nolist.exchange(0, std::memory_order_relaxed);
      const uint64_t full = g_sdc_solo_w_full.exchange(0, std::memory_order_relaxed);
      const uint64_t split = g_sdc_split_n.exchange(0, std::memory_order_relaxed);
      const uint64_t heads_w = g_sdc_head_n.exchange(0, std::memory_order_relaxed);
      const uint64_t lone_plans = nd_af_block_ ? std::exchange(nd_af_block_->sdc_lone_n, 0) : 0;
      {
        const auto avg = [&](int k, int i) { return z.c.part_n[k] ? z.c.part_ns[k][i] / z.c.part_n[k] : uint64_t{0}; };
        if (z.c.frames || placed || nolist)
          NdLog(SoloLine(z.c, all & kModeAll, placed, nolist, full, split) +
                fmt::format(" w_heads={} lone_plans={} feed_skip={} parts_item={}/{}/{}/{}/{}({}) "
                            "parts_old={}/{}/{}/{}/{}({}) lean={}/{} lean_no[key:{} gate:{} due:{} open:{} item:{}] "
                            "runc={}/{}({}) run_learn={} run_cmp={}/{} moved={} run_no[new:{} due:{} epoch:{} bind:{} "
                            "ring:{} window:{} cmd:{} off:{} memo:{}] run_forget={} run_reval={} mirror_runs={}/{} mirror_lean={} "
                            "issue_solo_ns={}/{} issue_head_ns={}/{}",
                            heads_w, lone_plans, z.c.feed_skip, avg(0, 0), avg(0, 1), avg(0, 2), avg(0, 3), avg(0, 4),
                            z.c.part_n[0], avg(1, 0), avg(1, 1), avg(1, 2), avg(1, 3), avg(1, 4), z.c.part_n[1],
                            z.c.lean, z.c.lean_try, z.c.lean_no[kLqKey], z.c.lean_no[kLqGate], z.c.lean_no[kLqDue],
                            z.c.lean_no[kLqOpen], z.c.lean_no[kLqItem], z.c.run_hit, z.c.run_try, z.c.run_hit_members,
                            z.c.run_learn, z.c.run_cmp - z.c.run_bad, z.c.run_cmp, z.c.run_moved, z.c.run_no[kRnNew],
                            z.c.run_no[kRnDue], z.c.run_no[kRnEpoch], z.c.run_no[kRnBind], z.c.run_no[kRnRing],
                            z.c.run_no[kRnWindow], z.c.run_no[kRnCmd], z.c.run_no[kRnOff], z.c.run_no[kRnMemo],
                            z.c.run_forget, z.c.run_reval, z.c.run_mirror, z.c.run_mirror_members,
                            z.c.lean_mirror, g_m61_issue_ns[0] / std::max<uint64_t>(g_m61_issue_n[0], 1), g_m61_issue_n[0],
                            g_m61_issue_ns[1] / std::max<uint64_t>(g_m61_issue_n[1], 1), g_m61_issue_n[1]));
      }
      g_m61_issue_ns[0] = g_m61_issue_ns[1] = g_m61_issue_n[0] = g_m61_issue_n[1] = 0;  // (the window)
      // (gta4_quest_sdc 8388608): the block map's side table over the window; bad must be 0.
      if (nd_af_block_ && nd_af_block_->fast.on) {
        auto& bf = nd_af_block_->fast;
        NdLog(fmt::format("sdc-bfast frames={} hit={} miss={} clear={} alloc_hit={} alloc_miss={} chk={} bad={}",
                          z.c.frames, bf.hit, bf.miss, bf.clear, bf.alloc_hit, bf.alloc_miss, bf.chk, bf.bad));
        bf.ResetCounts();
      }
      // The census of the records the class gate refuses (quest/ndp/ndp.inc SdcClsNote): p<phase>g<target-set
      // class>t<target kind>[v = VS-only]:<count>, the largest cells of the window.
      {
        std::vector<std::pair<uint32_t, uint32_t>> cells;
        uint64_t total = 0;
        for (uint32_t i = 0; i < 8 * 8 * 6 * 2; ++i) {
          const uint32_t n = (&g_sdc_cls_n[0][0][0][0] + i)->exchange(0, std::memory_order_relaxed);
          if (n) cells.emplace_back(n, i);
          total += n;
        }
        if (total) {
          std::sort(cells.begin(), cells.end(), std::greater<>());
          std::string line = fmt::format("sdc-cls frames={} refused={}", z.c.frames, total);
          for (size_t k = 0; k < cells.size() && k < 14; ++k) {
            const uint32_t i = cells[k].second;
            line += fmt::format(" p{}g{}t{}{}:{}", i / 96, i / 12 % 8, i / 2 % 6, (i & 1) ? "v" : "", cells[k].first);
          }
          NdLog(line);
        }
      }
      // The SR2 census of those records by the gates behind the class gate (quest/ndp/ndp.inc SdcFwNote) and the
      // pixel shaders of the forward pass into the scene: <file>:<clean>/<dynamic texture>.
      {
        uint32_t n[2][4];
        uint64_t total = 0;
        for (int a = 0; a < 2; ++a)
          for (int w = 0; w < 4; ++w) total += n[a][w] = g_sdc_fw_n[a][w].exchange(0, std::memory_order_relaxed);
        std::vector<std::tuple<uint32_t, uint32_t, const void*>> top;
        for (SdcFwSlot& slot : g_sdc_fw_ps) {
          const void* const ps = slot.ps.load(std::memory_order_relaxed);
          const uint32_t clean = slot.clean.exchange(0, std::memory_order_relaxed);
          const uint32_t dyn = slot.dyn.exchange(0, std::memory_order_relaxed);
          if (ps && (clean | dyn)) top.emplace_back(clean + dyn, clean, ps);
        }
        if (total) {
          std::sort(top.begin(), top.end(), std::greater<>());
          std::string line = fmt::format(
              "sdc-fw frames={} main[phase:{} iso:{} dyntex:{} clean:{}] other[phase:{} iso:{} dyntex:{} clean:{}] top:",
              z.c.frames, n[1][0], n[1][1], n[1][2], n[1][3], n[0][0], n[0][1], n[0][2], n[0][3]);
          for (size_t k = 0; k < top.size() && k < 12; ++k) {
            const NativeShader* const ps = static_cast<const NativeShader*>(std::get<2>(top[k]));
            const std::string& file = ps->filename;
            const size_t cut = file.find_last_of('/');
            line += fmt::format(" {}:{}/{}", cut == std::string::npos ? file : file.substr(cut + 1), std::get<1>(top[k]),
                                std::get<0>(top[k]) - std::get<1>(top[k]));
          }
          NdLog(line);
        }
      }
      z.c = SoloCounts{};
      z.t0 = now;
    }
    if (ndp_walk_frame_) ++z.c.frames;
  }
  sdc_solo_bits_ = solo | (all & (kModeHead | kModeItemFirst | kModeLean | kModeRun));
  if (nd_af_block_) nd_af_block_->fast.Set((all & kModeBfast) != 0);  // (the block map's side table)
  sdc_solo_cur_ = nullptr;
  sdc_run_head_sig_ = 0;
  sdc_run_ref_ = nullptr;
  if (!s.t0) s.t0 = now;
  if (now - s.t0 >= 5'000'000'000ull) {
    if (s.c.frames || s.c.natives) NdLog(Line(s.c, bits));
    s.c = Counts{};
    s.t0 = now;
  }
  s.walk_ctx = s.carrier_ctx = 0;
  s.carrier = SIZE_MAX;
  s.globals = 0;
  if ((!bits && !solo) || !ndp_walk_frame_) return;
  if (bits) ++s.c.frames;
  // What the proof reads besides the native, the head and the opener: constant for the frame.
  uint64_t g = Mix(0x610B, uint64_t(g_nd_af_lean) << 32 | uint64_t(native_descriptor_backend_));
  g = Mix(g, shader_registry_generation_.load(std::memory_order_relaxed));
  g = Mix(g, uint64_t(REXCVAR_GET(gta4_native_vertex_cache_order)) << 32 |
                 uint64_t(REXCVAR_GET(gta4_quest_compact_shared_key)) << 8 |
                 uint64_t(REXCVAR_GET(gta4_native_sampled_stage_biases) ? 1 : 0));
  g = Mix(g, std::bit_cast<uint32_t>(float(REXCVAR_GET(gta4_quest_texture_lod_bias))));
  g = Mix(g, uint64_t(std::bit_cast<uint32_t>(temporal::ReconstructionMipBias(temporal_configuration_, true))) << 32 |
                 std::bit_cast<uint32_t>(temporal::ReconstructionMipBias(temporal_configuration_, false)));
  g = Mix(g, uint64_t(g_nd_af_lite_counts.key_off) << 40 | uint64_t(g_ndp_r_hint_cv) << 8 |
                 uint64_t(nd_r4_comp4_ ? 2 : 0) | uint64_t(REXCVAR_GET(gta4_quest_bloom_off) ? 1 : 0));
  g = Mix(g, uint64_t(modern_shader_frame_.settings().enabled ? 1 : 0) << 1 | uint64_t(fusion_cloud_ready_ ? 1 : 0));
  s.globals = g;
}

// NdAfHeadIssue's walk begins (next to NdpWalkBegin): the walk's context, or none (a twin check frame keeps the
// production proof for its comparison; a shadow / reflection run is not a G walk; a view object that carries a field
// NdpFillView never writes would make the view's shared rest depend on which of the two objects is filled).
void Gta4NativeGraphicsSystem::SdcMemoWalkBegin(const NativeCommand& head, const NativeRenderingTarget& target,
                                                VkPipeline pipeline) {
  using quest_sdc_memo::Mix;
  QuestSdcMemoState& s = *g_sdc_memo;
  ++s.c.walks;
  s.walk_ctx = s.carrier_ctx = 0;
  s.carrier = SIZE_MAX;
  const NdAfMemberState::Run& run = nd_af_mp_->run;
  if (ndp_walk_check_ || run.shadow || run.refl || !run.entry || !run.entry->family || pipeline != run.base) return;
  for (const auto& view : ndp_view_)
    if (!view || view->environmental_data || view->environmental_data_hash || view->temporal_composite_mode ||
        view->split_postfx_applied || NdFactsIsolatedOf(*view) || view->light_trace_id)
      return;
  uint64_t w = Mix(s.globals, uint64_t(reinterpret_cast<uintptr_t>(pipeline)));
  w = Mix(w, uint64_t(reinterpret_cast<uintptr_t>(run.entry->family.get())));
  w = Mix(w, uint64_t(run.stream) << 32 | uint32_t(run.id_binding));
  w = Mix(w, NdAfTargetSig(target, true));
  w = Mix(w, uint64_t(run.entry->family->list.size()));
  (void)head;
  s.walk_ctx = w | 1u;
}

namespace {
// The opener's static words of the shared block (BuildSharedConstantKey's inputs besides the binding results, the
// target and the frame globals), or 0: an opener the memo does not serve behind.
template <typename Command>
uint64_t QuestSdcMemoOpenerSig(const Command& o, const void* r4_cmd) {
  using quest_sdc_memo::Mix;
  if (!o.pipeline_state || !o.shader_state || o.environmental_data || o.environmental_data_hash ||
      o.temporal_composite_mode || o.split_postfx_applied || &o == r4_cmd)
    return 0;
  const auto* ps = o.pipeline_state->pixel_shader_resource;
  uint64_t h = Mix(0x09E7, o.captured_fixed_function_state_hash);
  h = Mix(h, o.recorded_fixed_function_state_hash);
  h = Mix(h, uint64_t(o.shader_state->vertex_booleans) << 32 | o.shader_state->pixel_booleans);
  h = Mix(h, ps ? ps->hash : 0);
  h = Mix(h, uint64_t(CommandDevice(o.type, o.bytes.data())));
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) h = Mix(h, o.pipeline_state->render_targets[i].address);
  return h | 1u;
}
}  // namespace

// NdAfHeadProveNative, after the ring test and the binding source (`src`: a holder, or null = the opener): the memo's
// decision for native `di`. True (live): the native was appended to the run from its entry -- the caller returns
// kNdAfHeadOk without a view. False: the caller runs the full proof and reports it to SdcMemoAfter.
bool Gta4NativeGraphicsSystem::SdcMemoNative(size_t ci, uint32_t di, const quest_ndp::NdpDraw& d,
                                             const NativeCommand& carrier, const NativeCommand& opener,
                                             const NativeCommand* src, uint64_t exp_page, uint64_t exp_rest,
                                             const NativeCommand& head, VkPipeline pipeline,
                                             quest_sdc_memo::Try& t) {
  using namespace quest_sdc_memo;
  QuestSdcMemoState& s = *g_sdc_memo;
  Counts& c = s.c;
  ++c.natives;
  const auto miss = [&](Miss why) {
    t.why = why;
    ++c.why[why];
    return false;
  };
  if (di >= g_sdc_memo_frame.size() || !g_sdc_memo_frame[di].item) return miss(kMissNoItem);
  if (!s.walk_ctx) return miss(kMissOff);
  if (s.carrier != ci) {
    s.carrier = ci;
    // (step 4, a native head's run: the member was proven against the head -- its fingerprint, not the opener's
    // static words, is the context)
    const uint64_t o = sdc_run_head_sig_ ? sdc_run_head_sig_ : QuestSdcMemoOpenerSig(opener, nd_r4_cmd_);
    const bool d3 = nd_r3_chain_frame_ && nd_r3_chain_ && (nd_r3_chain_->d3.pending || nd_r3_chain_->d3.compare_due);
    s.carrier_ctx = o && !d3 ? Mix(s.walk_ctx, o) | 1u : 0;
  }
  if (!s.carrier_ctx) return miss(kMissOff);
  const Src& in = g_sdc_memo_frame[di];
  const bool untagged = Untagged(in.item);
  if (untagged) ++c.untagged;
  t.item = in.item;
  t.fp = in.fp;
  t.ctx = s.carrier_ctx;
  t.on = true;
  const bool live = (sdc_memo_bits_ & kModeLive) != 0;
  const uint32_t frame = uint32_t(SdcItemFrame());
  Miss why = kHit;
  const Entry* const e = s.table.Lookup(in.item, in.fp, s.carrier_ctx, frame, live, why);
  if (why != kHit && why != kMissRecheck) return miss(why);
  // ---- the per-frame conditions (each one the proof's own test, on the source instead of the view) ----
  NdAfMemberState::Run& run = nd_af_mp_->run;
  NdAfBlockState& b = *nd_af_block_;
  const NativeCommand& bs = src ? *src : opener;
  if (!bs.bindings_prepared || bs.failed_texture_mask || bs.descriptor_page != head.descriptor_page ||
      bs.descriptor_page >= native_descriptor_pages_.size() || bs.descriptor_copy != active_descriptor_copy_)
    return miss(kSoftBind);
  if (native_descriptor_paging_) {
    const NativeDescriptorPage& page = native_descriptor_pages_[bs.descriptor_page];
    if (page.frame_epoch != bs.image_descriptor_epoch ||
        bs.descriptor_page % NativeFrameContextRing::kSlotCount != active_frame_slot_)
      return miss(kSoftBind);
  }
  if ((uint64_t(bs.descriptor_page) << 32 | uint32_t(bs.descriptor_copy)) != exp_page) return miss(kSoftPage);
  if (!exp_rest) return miss(kSoftRest0);
  // (the reference of the shared rest's binding words: the opener, or a native head's own binding source)
  const NativeCommand& ref = sdc_run_ref_ ? *sdc_run_ref_ : opener;
  if (&bs != &ref && (bs.image_descriptor_epoch != ref.image_descriptor_epoch ||
                      bs.sampler_descriptor_epoch != ref.sampler_descriptor_epoch ||
                      bs.cached_descriptor_epoch != ref.cached_descriptor_epoch))
    return miss(kSoftEpoch);
  if (NdpWalkDue(ci, ndp_view_[0].get(), e->out.depth_rw != 0)) return miss(kSoftDue);
  if (run.members.empty()) return miss(kSoftWindow);
  const NdAfMemberState::Member& prev = run.members.back();
  Pos pos;
  NdAfBlock* blkp = nullptr;  // (the block map through the side table; off = the map lookups)
  if (!NdAfPositionOfKeyFast(b, e->out.key, true, prev.m.block, prev.m.j, pos.block, pos.j, blkp))
    return miss(kSoftBlock);
  NdAfBlock& blk = *blkp;
  if (pos.j >= blk.icount.size() || d.count != blk.icount[pos.j] || blk.layout.stride == 0 ||
      !quest_sdc_bfast::AllocOk(b.fast, b.allocs, pos.block, blk.alloc))
    return miss(kSoftBlock);
  if (run.next >= run.slots.size()) return miss(kSoftWindow);
  const auto [window, q] = run.slots[run.next];
  const NdAfFam& f = *run.entry->family;
  if (!NdAfLiveWindowContinues(false, prev.m.window, prev.m.q, window, q) ||
      uint64_t(window) + kNdAfRingWindowBytes > nd_window_ring_.capacity ||
      kNdAfWinRecords + (uint64_t(q) + 1) * f.list.size() * 16 > kNdAfRingWindowBytes || q >= 4096 ||
      pos.j >= 65536 || !blk.icount[pos.j])
    return miss(kSoftWindow);
  if (!NdpWalkHeadIntact(pipeline)) return miss(kSoftTrip);
  // ---- a decision ----
  t.out = e->out;
  t.pos = pos;
  if (why == kMissRecheck) {  // live: this frame the full proof runs and is compared with the entry
    t.decided = true;
    return miss(kMissRecheck);
  }
  ++c.why[kHit];
  if (untagged) ++c.untagged_hit;
  t.why = kHit;
  t.decided = true;
  if (!live) {
    if ((sdc_memo_bits_ & kModeNc) && (++s.tick % kNcEvery) == 0) {
      t.nc = true;
      t.nc_field = NcFlip(t.out, s.nc_rot++);
    }
    return false;  // shadow: the full proof runs and is compared (SdcMemoAfter)
  }
  // Live: appended from the entry -- NdAfHeadProveNative's acceptance with the source in the view's place.
  const uint64_t t0 = (++s.tick & 63u) == 0 ? QcpuNowNs() : 0;
  NdAfMemberState::Member m;
  m.command = &carrier;
  m.m.block = pos.block;
  m.m.j = pos.j;
  m.m.window = window;
  m.m.q = q;
  m.m.ibase = blk.ibase[pos.j];
  m.m.icount = blk.icount[pos.j];
  m.m.stencil = e->out.stencil;
  m.vbase = blk.vbase[pos.j];
  m.vcount = blk.vcount[pos.j];
  NdAfLshSlotsLite(nd_window_ring_.mapping + window, q, f.list, bs, e->out.lod.data());
  blk.last_use = b.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, b.cache.stamp);
  NdAfMemberState::NativeCopy nc;
  nc.views = bs.quest_sampled_views;
  nc.ps = static_cast<const NativeShader*>(e->out.ps);
  nc.icount = m.m.icount;
  m.native = uint32_t(run.native_copies.size());
  run.native_copies.push_back(nc);
  run.members.push_back(m);
  ++run.next;
  ++c.served;
  if (t0) [[unlikely]] {
    c.memo_ns += QcpuNowNs() - t0;
    ++c.memo_timed;
  }
  return true;
}

// The full proof of a native the memo looked at ended with `why` (`x`: its context, `view`: its record view; null
// when the view could not be filled). Compares the memo's decision with it, then learns the result.
void Gta4NativeGraphicsSystem::SdcMemoAfter(quest_sdc_memo::Try& t, uint8_t why, const NdAfProveCtx* x,
                                            const NativeCommand* view) {
  using namespace quest_sdc_memo;
  if (!t.on) return;
  QuestSdcMemoState& s = *g_sdc_memo;
  Counts& c = s.c;
  if (t.t0) [[unlikely]] {
    c.full_ns += QcpuNowNs() - t.t0;
    ++c.full_timed;
  }
  Full full;
  full.ok = why == kNdAfHeadOk && x && view;
  Pos full_pos;
  if (full.ok) {
    full.out.key = x->pf.key;
    full.out.block = full_pos.block = x->pf.block;
    full.out.j = full_pos.j = x->pf.j;
    full.out.icount = x->pf.icount;
    full.out.stencil = x->pf.stencil;
    std::copy_n(x->lod.begin(), size_t(kShaderTextureCount), full.out.lod.begin());
    full.out.ps = view->pipeline_state ? view->pipeline_state->pixel_shader_resource : nullptr;
    full.out.vc = x->pf.vc ? 1 : 0;
    full.out.depth_rw = view->fixed_function_state.depth_enable && view->fixed_function_state.depth_write_enable;
    ++c.full_ok;
  } else {
    ++c.full_no;
  }
  if (t.decided) {
    // A key that moved (accepted, or refused at its block lookup) is a vc relearn only when both keys are this draw's
    // canonical pair -- the solo's check (SdcSoloLearn, HeadVcOnly): the proof's own key function on the view, flag
    // forced off / on, on the stream the proof required (= the run's). A shadow run's key carries a span tag the pair
    // lacks: left unfilled there (strict; the walk context is off for shadow runs anyway).
    const NdAfMemberState::Run& run = nd_af_mp_->run;
    if (x && view && (full.ok || why == kNdAfHeadKey) && x->pf.key != t.out.key && !run.shadow && view->index_buffer &&
        view->pipeline_state && view->bytes.size() >= sizeof(DrawIndexedPrimitiveCommand) &&
        run.stream < kVertexStreamCount && view->vertex_buffers[run.stream]) {
      DrawIndexedPrimitiveCommand draw{};
      std::memcpy(&draw, view->bytes.data(), sizeof(draw));
      const auto key_with = [&](bool flag) {
        return NdAfMemberKeyOfCommand([](uint64_t hash, uint64_t value) { return NdMix(hash, value); }, *view,
                                      run.stream, draw.start_index, draw.index_count, draw.base_vertex, flag,
                                      [](const NativeVertexCacheRange&) { return true; });
      };
      // (flag true with no range in the buffer's table gives the flagless key: then only one key exists)
      full.k0 = key_with(false);
      full.k1 = key_with(true);
    }
    uint32_t diff = Diff(t.out, t.pos, full, full_pos, size_t(kShaderTextureCount));
    // (the range became ready and the reordered key has no block yet: the vc relearn event, not a wrong accept)
    if (!full.ok && x && VcRefusal(t.out, why == kNdAfHeadKey, x->pf.key, x->pf.vc, full.k0, full.k1))
      diff = 1u << kFVc;
    if (t.nc) {
      ++c.nc_inj;
      if (diff & (1u << t.nc_field)) ++c.nc_trip;
    } else {
      ++c.cmp;
      if (!diff) ++c.cmp_ok;
      for (uint32_t k = 0; k < kFieldCount; ++k)
        if (diff & (1u << k)) ++c.bad[k];
      if ((diff & kBadMask) && s.bad_logs++ < 8)
        NdLog(fmt::format("sdc-memo DIFF f={} item={:x} fields=0x{:x} why={} key={:x}/{:x} vc={}/{} pos={:x}.{}/{:x}.{} "
                          "icount={}/{}",
                          diagnostic_submitted_frame_, t.item, diff, why, t.out.key, x ? x->pf.key : 0, t.out.vc,
                          x ? int(x->pf.vc) : -1, t.pos.block, t.pos.j, full_pos.block, full_pos.j, t.out.icount,
                          full.out.icount));
    }
  } else if (t.why >= kSoftBind) {
    if (full.ok) ++c.soft_full_ok;
    else ++c.soft_full_no;
  }
  if (!full.ok) {
    // A native the proof refuses has no entry to serve from (the conditions that refused it may be static).
    if (t.why == kHit || t.why == kMissRecheck) s.table.Forget(t.item);
    return;
  }
  // Learn: a new item, a moved fingerprint / context, a recheck, or a shadow hit (the entry refreshed with the same).
  if (t.why == kMissNew || t.why == kMissFp || t.why == kMissCtx || t.why == kMissRecheck || t.why == kHit) {
    const int r = s.table.Learn(t.item, t.fp, t.ctx, uint32_t(SdcItemFrame()), full.out);
    if (t.why == kMissNew) ++c.learn;
    else if (t.why != kHit) ++c.relearn;
    if (r == 2) ++c.evict;
  }
}

// ------------------------------------------------------------------------------------------------ SR1 step 2b ----
// The solo issue. WHERE: the fast single path of a G native (graphics_system.cpp, GFAST), at the point of its
// RecordIndexedPrimitive -- the frame is quiet, no due lies on the carrier's index, the view's target is the open
// scope's, its O-CL-G entry is open and the block feed has taken the view. A solo is a lone draw: its run has one
// member, itself.
//
// WHAT THE OLD BODY DOES THERE (RecordIndexedPrimitive -> BindCommonDrawState, then the draw): the stock pipeline, the
// page's descriptor sets, the viewport / scissor / depth bias / stencil / blend constants of its fixed state, set 2 =
// {its VS ring copy, its PS ring copy, its shared block}, its vertex and index buffers, one draw.
// WHAT THE ISSUE DOES: the MEMBER pipeline of that stock pipeline (the pipeline every A-full run of the family draws
// with), the same descriptor sets, the same five dynamic states -- learned from the state cache at the old body's
// draw and emitted through the same cache --, the window set at {its own window, its PS ring copy, its shared block
// without the L_sh registers}, the block of its key, one draw of the block's range at slot 0. Its L_sh registers
// (texture / sampler indices of this frame, LOD biases) are written into record 0 as the head issue writes a member's.
// The picture is the A-full form of the same draw; the O-CL-G sample compares it with the old body pixel by pixel.

namespace {
// The context of a solo's head facts: the frame globals of the proof memo (they cover the shared key's and the LOD
// rule's), the target, and what the dynamic state adds.
template <typename Target>
uint64_t QuestSdcSoloCtx(uint64_t globals, const Target& target) {
  using quest_sdc_memo::Mix;
  uint64_t c = Mix(globals, NdAfTargetSig(target, true));
  c = Mix(c, uint64_t(std::bit_cast<uint32_t>(float(REXCVAR_GET(gta4_native_depth_bias_constant_scale)))) << 32 |
                 std::bit_cast<uint32_t>(float(REXCVAR_GET(gta4_native_depth_bias_slope_scale))));
  c = Mix(c, uint64_t(REXCVAR_GET(gta4_native_debug_gpu_attribution)) << 32 |
                 uint64_t(REXCVAR_GET(gta4_quest_nd_runs_family)));
  return c | 1u;
}
}  // namespace

// Step 5a (kModeItemFirst): a solo was drawn from its item before the feed saw it -- the feed's open run ends here.
void Gta4NativeGraphicsSystem::SdcSoloFeedEnd() {
  NdAfBlockEndRun(kNdAfEndLink);
  if (g_sdc_solo) ++g_sdc_solo->c.feed_skip;
}
// A timed solo of the fast single path (1 of 16): t0 its start, pt[0..3] after the view fill, after the eligibility
// and target, before the feed / draw, after the draw.
void Gta4NativeGraphicsSystem::SdcSoloParts(uint64_t t0, const uint64_t* pt, bool served) {
  if (!g_sdc_solo || !pt[0] || !pt[1] || !pt[2] || !pt[3]) return;
  quest_sdc_memo::SoloCounts& c = g_sdc_solo->c;
  const int k = served ? 0 : 1;
  c.part_ns[k][0] += pt[0] - t0;
  c.part_ns[k][1] += pt[1] - pt[0];
  c.part_ns[k][2] += pt[2] - pt[1];
  c.part_ns[k][3] += pt[3] - pt[2];
  c.part_ns[k][4] += QcpuNowNs() - pt[3];
  ++c.part_n[k];
}

// GFAST, in place of RecordIndexedPrimitive for a solo: true = drawn from its item.
bool Gta4NativeGraphicsSystem::SdcSoloBefore(VkCommandBuffer command_buffer, uint32_t di, const quest_ndp::NdpDraw& d,
                                             const NativeCommand& view, const NativeRenderingTarget& target,
                                             bool ring_ok, size_t ci, uint32_t sub, const NativeCommand& carrier,
                                             const NativeCommand& source, uint32_t* followers,
                                             const NativeCommand* lean_bind, uint64_t lean_ctx) {
  using namespace quest_sdc_memo;
  sdc_solo_cur_ = nullptr;
  if (!g_sdc_solo || !(sdc_solo_bits_ & kModeSoloAny)) return false;
  QuestSdcSoloState& s = *g_sdc_solo;
  SoloCounts& c = s.c;
  QuestSdcSoloCur& cur = s.cur;
  cur = QuestSdcSoloCur{};
  // Step 5b (SdcLeanTry): `lean_bind` = the binding source the view would copy its binding results from (`view` is
  // then not a view and is not read); a miss counts nothing and leaves nothing for the old body -- the fast single
  // path takes the solo next and calls again with its view.
  const bool lean = lean_bind != nullptr;
  const NativeCommand& bind = lean ? *lean_bind : view;
  if (!lean) ++c.solos;
  const auto miss = [&](SoloWhy why) {
    if (lean) {
      ++c.lean_no[kLqItem];
      sdc_solo_cur_ = nullptr;
      return false;
    }
    ++c.why[why];
    cur.why = why;
    return false;
  };
  if (di >= g_sdc_memo_frame.size() || !g_sdc_memo_frame[di].item || !g_sdc_memo || !g_sdc_memo->globals ||
      !nd_af_mp_ || !nd_af_block_ || native_draw_state_cache_.deferring())
    return miss(kSwOff);
  const Src& in = g_sdc_memo_frame[di];
  const bool live = (sdc_solo_bits_ & kModeSoloLive) != 0;
  cur.on = true;
  cur.item = in.item;
  cur.fp = in.fp;
  cur.v_ps = in.v_ps;
  cur.window = in.window;
  cur.regs = in.regs & ~kSrcHead;
  cur.ps_off = d.ps_off;
  const uint32_t in_regs = in.regs & ~kSrcHead;
  cur.ctx = lean ? lean_ctx : QuestSdcSoloCtx(g_sdc_memo->globals, target);
  sdc_solo_cur_ = &cur;  // (the old body's draw of this view learns / compares: SdcSoloLearn)
  cur.learn = !live;     // shadow: every draw is compared; live: only where the entry is missing or due (below)
  if ((++s.tick & 15u) == 0) cur.t0 = QcpuNowNs();
  if (in.window == UINT32_MAX) return miss(kSwNoWin);
  if (lean && (in.regs & kSrcHead)) return miss(kSwOff);  // (a head: its run needs its view)
  const uint32_t frame = uint32_t(SdcItemFrame());
  Miss mw = kHit;
  const HeadEntry* const e = s.table.Lookup(in.item, in.fp, cur.ctx, frame, live, mw);
  if (mw == kMissNew || mw == kMissFp || mw == kMissCtx) {
    cur.learn = true;
    return miss(mw == kMissNew ? kSwNew : mw == kMissFp ? kSwFp : kSwCtx);
  }
  if (mw == kMissRecheck) cur.learn = true;
  // (an entry without a member pipeline: the old body's draw taught nothing -- tried again at the item's recheck)
  if (!e->out.member) return miss(kSwPipe);
  // ---- this frame's conditions ----
  if (!ring_ok || !d.ps_off || !nd_window_ring_.mapping) return miss(kSwRing);
  NdAfMemberState& mp = *nd_af_mp_;
  NdAfBlockState& b = *nd_af_block_;
  if (mp.run.open || nd_af_live_open_) return miss(kSwOpen);
  const VkPipeline base = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(e->out.base));
  const auto entry = mp.entries.find(base);
  if (entry == mp.entries.end() || entry->second.status != kNdAfMpReady || !entry->second.member ||
      NativeVulkanHandleIdentity(entry->second.member) != e->out.member || !entry->second.family ||
      entry->second.family.get() != e->out.family || entry->second.family->session_off ||
      entry->second.family->list.size() != e->out.list_n ||
      !(entry->second.family->mask_bits & REXCVAR_GET(gta4_quest_nd_runs_family) & ~kNdAfFamilyShadow))
    return miss(kSwPipe);
  const NdAfFam& fam = *entry->second.family;
  if (in_regs != e->out.list_n || uint64_t(in.window) + kNdAfRingWindowBytes > nd_window_ring_.capacity ||
      kNdAfWinRecords + uint64_t(e->out.list_n) * 16 > kNdAfRingWindowBytes)
    return miss(kSwWindow);
  uint64_t block = 0;
  uint32_t j = 0;
  NdAfBlock* blkp = nullptr;
  if (!NdAfPositionOfKeyFast(b, e->out.key, false, 0, 0, block, j, blkp)) return miss(kSwBlock);
  NdAfBlock& blk = *blkp;
  if (j >= blk.icount.size() || j >= 65536 || !blk.icount[j] || d.count != blk.icount[j] || blk.layout.stride == 0)
    return miss(kSwBlock);
  const auto alloc = b.allocs.find(blk.alloc);
  if (alloc == b.allocs.end()) return miss(kSwBlock);
  const auto bpage = b.pages.find(alloc->second.page);
  if (bpage == b.pages.end() || !bpage->second.buffer) return miss(kSwBlock);
  const QuestSdcSoloShared* shared = nullptr;
  for (const QuestSdcSoloShared& x : s.shared)
    if (x.id == e->out.shared) shared = &x;
  if (!shared) return miss(kSwShared);
  const uint32_t slot = active_frame_slot_;
  if (native_descriptor_backend_ != NativeDescriptorBackend::kIndexed || !bind.bindings_prepared ||
      bind.failed_texture_mask || bind.descriptor_page >= native_descriptor_pages_.size() ||
      bind.descriptor_copy != active_descriptor_copy_ || slot >= nd_window_sets_.size() || !nd_window_sets_[slot] ||
      !frame_constant_arenas_[slot].storage.buffer)
    return miss(kSwSets);
  const NativeDescriptorPage& page = native_descriptor_pages_[bind.descriptor_page];
  if (native_descriptor_paging_ && (page.frame_epoch != bind.image_descriptor_epoch ||
                                    bind.descriptor_page % NativeFrameContextRing::kSlotCount != slot))
    return miss(kSwSets);
  const std::array<VkDescriptorSet, kDescriptorSetCount> sets = {
      page.descriptor_sets[0], descriptor_sets_[active_descriptor_copy_][kNativeMergedStorageSet]};
  for (const VkDescriptorSet set : sets)
    if (!set) return miss(kSwSets);
  // ---- a decision ----
  cur.decided = true;
  cur.out = e->out;
  if (mw == kMissRecheck) return miss(kSwRecheck);  // (live: this frame the old body draws it and is compared)
  if (!lean) ++c.why[kSwDecided];
  cur.why = kSwDecided;
  if (!live) return false;  // shadow
  // ---- the issue ----
  // Its shared block (one upload a frame per block; the arena finds a block of this identity again).
  NativeUploadAllocation shared_allocation{};
  const uint64_t shared_identity = (uint64_t{1} << 63) | (e->out.shared >> 1);
  if (!FindFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity, shared_allocation)) {
    if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity,
                                        std::span<const uint8_t>(shared->bytes.data(), shared->bytes.size()), false,
                                        shared_allocation, 0, false))
      return miss(kSwShared);
    ++c.shared_up;
  }
  if (shared_allocation.buffer != frame_constant_arenas_[slot].storage.buffer) return miss(kSwShared);
  const uint64_t t0 = cur.t0;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  // The recorder's part of its record: the L_sh registers of slot 0 (as NdAfHeadProve writes a member's).
  NdAfLshSlotsLite(nd_window_ring_.mapping + in.window, 0, fam.list, bind, e->out.lod.data());
  // The stock draw's sets 0..1 and dynamic state, through the state cache (emitted only where they change).
  StageNativeFlightResource(NativeFlightResourceKind::kDescriptorPool, NativeVulkanHandleIdentity(page.pool));
  auto& cache = native_draw_state_cache_;
  const VkPipeline member = entry->second.member;
  if (cache.UpdatePipeline(e->out.member, true, (g_r11 & quest_r11::kDynPersist) != 0))
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, member);
  std::array<uint64_t, kDescriptorSetCount> set_ids{};
  for (size_t i = 0; i < sets.size(); ++i) set_ids[i] = NativeVulkanHandleIdentity(sets[i]);
  if (cache.UpdateDescriptors(NativeVulkanHandleIdentity(pipeline_layout_), set_ids))
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0,
                                kDescriptorSetCount, sets.data(), 0, nullptr);
  if (cache.UpdateViewport(e->out.viewport)) {
    const auto& v = e->out.viewport;
    const VkViewport viewport{std::bit_cast<float>(v[0]), std::bit_cast<float>(v[1]), std::bit_cast<float>(v[2]),
                              std::bit_cast<float>(v[3]), std::bit_cast<float>(v[4]), std::bit_cast<float>(v[5])};
    dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  }
  if (cache.UpdateScissor(e->out.scissor)) {
    const auto& r = e->out.scissor;
    const VkRect2D scissor{{int32_t(r[0]), int32_t(r[1])}, {uint32_t(r[2]), uint32_t(r[3])}};
    dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  }
  if (cache.UpdateDepthBias(e->out.depth_bias))
    dfn.vkCmdSetDepthBias(command_buffer, std::bit_cast<float>(e->out.depth_bias[0]),
                          std::bit_cast<float>(e->out.depth_bias[1]), std::bit_cast<float>(e->out.depth_bias[2]));
  if (cache.UpdateStencil(e->out.stencil)) {
    for (uint32_t face = 0; face < 2; ++face) {
      const VkStencilFaceFlags flag = face ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
      dfn.vkCmdSetStencilReference(command_buffer, flag, e->out.stencil[face * 3 + 0]);
      dfn.vkCmdSetStencilCompareMask(command_buffer, flag, e->out.stencil[face * 3 + 1]);
      dfn.vkCmdSetStencilWriteMask(command_buffer, flag, e->out.stencil[face * 3 + 2]);
    }
  }
  if (cache.UpdateBlendConstants(e->out.blend)) {
    const std::array<float, 4> blend = std::bit_cast<std::array<float, 4>>(e->out.blend);
    dfn.vkCmdSetBlendConstants(command_buffer, blend.data());
  }
  // Step 4 (gta4_quest_sdc 524288): a head solo whose window holds more records -- its members -- issues its whole run
  // here: the natives right behind it that continue its window are proven as a walk proves them (the proof memo of
  // step 2a serves them) and drawn with the head by one NdAfLiveIssue. No member proven: the head alone, below.
  if ((in.regs & kSrcHead) && followers && (sdc_solo_bits_ & kModeHead)) [[unlikely]] {
    uint32_t offered = 0;
    {
      uint32_t w = in.window, q = 0;
      for (uint32_t k = sub + 1; k < carrier.quest_ndp_count; ++k) {
        const uint64_t dk_i = uint64_t(carrier.quest_ndp_first) + k;
        if (dk_i >= g_ndp_frame_draws.size()) break;
        const quest_ndp::NdpDraw& dk = g_ndp_frame_draws[size_t(dk_i)];
        if ((dk.flags & quest_ndp::kFlagGSolo) || !quest_ndp::NdpStamped(dk, dk.ring_serial) ||
            dk.aux >= g_ndp_frame_facts.size() || !NdAfLiveWindowContinues(false, w, q, dk.af_window, dk.af_q))
          break;
        w = dk.af_window;
        q = dk.af_q;
        ++offered;
      }
    }
    if (offered) {
      ++c.heads;
      c.run_offered += offered;
      // The run as the head's acceptance would leave it (NdAfLiveAccept), with the item's values.
      NdAfMemberState::Run& run = mp.run;
      run = NdAfMemberState::Run{};
      run.open = true;
      run.head = true;
      run.entry = &entry->second;
      run.base = base;
      run.stream = e->out.stream;
      run.id_binding = e->out.id_binding;
      run.stride = blk.layout.stride;
      run.pixel_offset = d.ps_off;
      run.shared_offset = uint32_t(shared_allocation.offset);
      run.slots.emplace_back(in.window, 0u);
      {
        uint32_t k = sub + 1;
        for (uint32_t n = 0; n < offered; ++n, ++k) {
          const quest_ndp::NdpDraw& dk = g_ndp_frame_draws[carrier.quest_ndp_first + k];
          run.slots.emplace_back(dk.af_window, uint32_t(dk.af_q));
        }
      }
      run.next = 1;
      // (the proof's head-validity tripwire reads set 2 as the head left it: the item's offsets)
      ubo_bound_offsets_[1] = d.ps_off;
      ubo_bound_offsets_[2] = uint32_t(shared_allocation.offset);
      NdAfMemberState::Member hm;
      hm.command = &carrier;
      hm.m.block = block;
      hm.m.j = j;
      hm.m.window = in.window;
      hm.m.q = 0;
      hm.m.ibase = blk.ibase[j];
      hm.m.icount = blk.icount[j];
      hm.m.stencil = e->out.stencil;
      hm.vbase = blk.vbase[j];
      hm.vcount = blk.vcount[j];
      hm.ubo_layout = ubo_bound_layout_;
      hm.ubo_set = ubo_bound_set_;
      hm.ubo_offsets = ubo_bound_offsets_;
      run.members.push_back(hm);
      // A stand-in of the head for the proofs (its view is one of two objects a member's view may overwrite): what
      // NdAfHeadProve reads of a head -- the descriptor page and the booleans.
      if (!sdc_head_cmd_) {
        sdc_head_cmd_ = std::make_unique<NativeCommand>();
        sdc_head_shader_ = std::make_shared<NativeShaderState>();
      }
      NativeCommand& hc = *sdc_head_cmd_;
      hc.type = CommandType::kDrawIndexedPrimitive;
      hc.descriptor_page = view.descriptor_page;
      hc.descriptor_copy = view.descriptor_copy;
      hc.image_descriptor_epoch = view.image_descriptor_epoch;
      sdc_head_shader_->vertex_booleans = view.shader_state ? view.shader_state->vertex_booleans : 0;
      sdc_head_shader_->pixel_booleans = view.shader_state ? view.shader_state->pixel_booleans : 0;
      hc.shader_state = ResourceRef<NativeShaderState>::Raw(sdc_head_shader_.get());
      const uint64_t exp_page = uint64_t(view.descriptor_page) << 32 | uint32_t(view.descriptor_copy);
      sdc_run_head_sig_ = Mix(in.fp, 0x4EAD) | 1u;
      sdc_run_ref_ = &source;
      NdpWalkBegin(hc, target, base);
      uint32_t proven = 0;
      // Step 6 (gta4_quest_sdc 4194304): the whole run from its entry; else member by member, then remembered.
      const bool run_mode = (sdc_solo_bits_ & kModeRun) != 0;
      QuestSdcRunLook look;
      const uint32_t first_follower = carrier.quest_ndp_first + sub + 1;
      const bool run_looked = run_mode && SdcRunLook(in.item, in.fp, first_follower, offered, &look);
      if (run_looked && look.entry && !look.due &&
          SdcRunServe(look.entry, ci, first_follower, offered, carrier, hc, source, exp_page, base)) {
        proven = offered;
      } else {
        // (the head's shared rest, from its view -- still intact: no other view was filled since)
        const uint64_t exp_rest = NdSharedRest(view, target, nullptr);
        if (exp_rest)
          for (; proven < offered; ++proven)
            if (NdAfHeadProveNative(ci, sub + 1 + proven, exp_page, exp_rest, hc, target, base) != kNdAfHeadOk) break;
        if (run_looked && proven == offered) {
          SdcRunLearn(&look, first_follower, offered);
        } else if (look.entry) {
          // A member the proof refuses now (its item is forgotten: the proof memo proves it in full again next
          // time) takes the run's entry with it -- an entry never outlives the proof of one of its members.
          look.entry->sig = 0;
          ++c.run_forget;
        }
      }
      sdc_run_head_sig_ = 0;
      sdc_run_ref_ = nullptr;
      if (proven) {
#if REX_PLATFORM_ANDROID
        quest_stereo::NoteSampledViews(command_buffer, view.quest_sampled_views.data(),
                                       uint32_t(view.quest_sampled_views.size()));
        if (const NativeShader* ps = view.pipeline_state->pixel_shader_resource)
          quest_stereo::NoteDrawShader(command_buffer, ps->filename.c_str());
        for (size_t m = 1; m < run.members.size(); ++m) {
          if (run.members[m].native == UINT32_MAX) continue;
          const NdAfMemberState::NativeCopy& nc = run.native_copies[run.members[m].native];
          quest_stereo::NoteSampledViews(command_buffer, nc.views.data(), uint32_t(nc.views.size()));
          if (nc.ps) quest_stereo::NoteDrawShader(command_buffer, nc.ps->filename.c_str());
        }
#endif
        NdAfLiveIssue(command_buffer, kNdAfIssueHead);  // (binds, segments; resets the state cache and set 2's tracker)
        *followers = proven;
        ++c.runs;
        c.run_members += proven;
        if (carrier.quest_ndp_flags & kNdpCarrierMirror) [[unlikely]] {
          ++c.run_mirror;
          c.run_mirror_members += proven;
        }
        ++c.served;
        if (t0) [[unlikely]] {
          const uint64_t m61_issue = QcpuNowNs() - t0;  // ([1] = the head run)
          c.issue_ns += m61_issue; g_m61_issue_ns[1] += m61_issue; ++g_m61_issue_n[1]; ++c.issue_timed;
        }
        return true;
      }
      mp.run = NdAfMemberState::Run{};  // (no member: the head is drawn alone below)
      ubo_bound_layout_ = VK_NULL_HANDLE;
    }
  }
  // Set 2: its window, its PS ring copy, its shared block; the block's buffers; the draw of slot 0.
  NdAfBindWindowSet(command_buffer, in.window, d.ps_off, uint32_t(shared_allocation.offset));
  const VkBuffer buffers[1] = {bpage->second.buffer};
  const VkDeviceSize block_base = alloc->second.offset;
  VkDeviceSize vb_offset = block_base + blk.layout.vb_offset, id_offset = block_base + blk.layout.id_offset;
  dfn.vkCmdBindVertexBuffers(command_buffer, e->out.stream, 1, buffers, &vb_offset);
  dfn.vkCmdBindVertexBuffers(command_buffer, e->out.id_binding, 1, buffers, &id_offset);
  dfn.vkCmdBindIndexBuffer(command_buffer, bpage->second.buffer, block_base + blk.layout.ib_offset,
                           blk.layout.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
  dfn.vkCmdDrawIndexed(command_buffer, blk.icount[j], 1, blk.ibase[j], 0, kNdAfLiveBias - j);
  // What moved behind the trackers: the two vertex bindings, the push constants, set 2.
  cache.KeepAfterExternalDraw(e->out.member, e->out.stream, e->out.id_binding, e->out.stencil);
  ubo_bound_layout_ = VK_NULL_HANDLE;
  blk.last_use = b.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, b.cache.stamp);
#if REX_PLATFORM_ANDROID
  // The bind side effects of a draw the record loop does not record itself (as the head issue's for a member).
  quest_stereo::NoteSampledViews(command_buffer, bind.quest_sampled_views.data(),
                                 uint32_t(bind.quest_sampled_views.size()));
  // (the view's pixel shader object is the record's: NdpRecMatOf)
  if (const NativeShader* ps = lean ? static_cast<const NativeShader*>(d.ps)
                                    : view.pipeline_state->pixel_shader_resource)
    quest_stereo::NoteDrawShader(command_buffer, ps->filename.c_str());
#endif
  if (lean) {
    ++c.solos;
    ++c.why[kSwDecided];
    ++c.lean;
    sdc_solo_cur_ = nullptr;
  }
  ++c.served;
  if (t0) [[unlikely]] {
    const uint64_t m61_issue = QcpuNowNs() - t0;  // ([0] = the solo issue)
    c.issue_ns += m61_issue; g_m61_issue_ns[0] += m61_issue; ++g_m61_issue_n[0]; ++c.issue_timed;
  }
  return true;
}

// ---- step 6 (kModeRun): a native head's run from its entry ----
// The signature of the run the head offers (its item and fingerprint, the walk's context, each follower's item and
// fingerprint in order), whether a follower's recheck is due this frame, and the entry of that signature. False: no
// walk context (the proof memo does not serve this walk either) or a follower without an item.
bool Gta4NativeGraphicsSystem::SdcRunLook(uint64_t head_item, uint64_t head_fp, uint32_t first_follower,
                                          uint32_t offered, void* look_out) {
  using namespace quest_sdc_memo;
  QuestSdcRunLook& look = *static_cast<QuestSdcRunLook*>(look_out);
  QuestSdcSoloState& s = *g_sdc_solo;
  SoloCounts& c = s.c;
  ++c.run_try;
  const QuestSdcMemoState& ms = *g_sdc_memo;
  const bool d3 = nd_r3_chain_frame_ && nd_r3_chain_ && (nd_r3_chain_->d3.pending || nd_r3_chain_->d3.compare_due);
  if (!ms.walk_ctx || d3 || !(sdc_memo_bits_ & kModeLive) ||
      uint64_t(first_follower) + offered > g_sdc_memo_frame.size()) {
    ++c.run_no[kRnOff];
    return false;
  }
  look.ctx = Mix(ms.walk_ctx, sdc_run_head_sig_) | 1u;
  look.head_fp = head_fp;
  uint64_t sig = Mix(Mix(head_item, head_fp), look.ctx);
  sig = Mix(sig, offered);
  const uint32_t frame = uint32_t(SdcItemFrame());
  for (uint32_t n = 0; n < offered; ++n) {
    const Src& f = g_sdc_memo_frame[first_follower + n];
    if (!f.item) {
      ++c.run_no[kRnOff];
      return false;
    }
    sig = Mix(sig, f.fp ^ Mix(f.item, n));
    if (Table::RecheckDue(f.item, frame)) look.due = true;
  }
  look.sig = sig | 1u;
  if (s.runs.empty()) s.runs.resize(kQuestSdcRunEntries);
  QuestSdcRunEntry& e = s.runs[size_t(look.sig % kQuestSdcRunEntries)];
  if (e.sig == look.sig && e.n == offered && e.ctx == look.ctx && e.head_fp == head_fp && e.m.size() == offered)
    look.entry = &e;
  if (!look.entry) ++c.run_no[kRnNew];
  else if (look.due) ++c.run_no[kRnDue];
  return true;
}

// The run's members from its entry: every member's frame conditions first (the proof memo's own, on its binding
// source), then all of them appended as NdAfHeadProveNative appends a proven native. False: nothing appended.
bool Gta4NativeGraphicsSystem::SdcRunServe(const void* entry_in, size_t ci, uint32_t first_follower, uint32_t offered,
                                           const NativeCommand& carrier, const NativeCommand& head,
                                           const NativeCommand& head_source, uint64_t exp_page, VkPipeline base) {
  using namespace quest_sdc_memo;
  const QuestSdcRunEntry& e = *static_cast<const QuestSdcRunEntry*>(entry_in);
  QuestSdcSoloState& s = *g_sdc_solo;
  SoloCounts& c = s.c;
  NdAfMemberState::Run& run = nd_af_mp_->run;
  NdAfBlockState& b = *nd_af_block_;
  const auto no = [&](RunNo why) {
    ++c.run_no[why];
    return false;
  };
  if (e.memo_epoch != g_sdc_memo->table.Epoch()) return no(kRnMemo);
  // (a block left the cache since the entry was learned: its own positions are checked again below)
  const bool revalidate = e.evict_epoch != b.cache.evict_epoch;
  if (run.members.size() != 1 || !run.entry || !run.entry->family || run.slots.size() != size_t(offered) + 1 ||
      !ndp_view_[0] || ci == 0 || ci >= current_frame_.size())
    return no(kRnCmd);
  if (!NdpWalkHeadIntact(base) || NdpWalkDue(ci, ndp_view_[0].get(), e.all_depth_rw)) return no(kRnCmd);
  // The carrier's opener, as NdAfHeadProveNative resolves it (the source of a member without a holder).
  size_t oi = ci;
  while (oi > 1 && CmdC(oi - 1).type == kQuestNdpCarrierCommand && (CmdC(oi - 1).quest_ndp_flags & kNdpCarrierG)) --oi;
  const NativeCommand& opener = CmdC(oi - 1);
  if (!(carrier.quest_ndp_flags & kNdpCarrierG) || opener.type != CommandType::kDrawIndexedPrimitive ||
      !opener.pipeline_state)
    return no(kRnCmd);
  const NdAfFam& f = *run.entry->family;
  const bool tex = (carrier.quest_ndp_flags & kNdpCarrierTex) != 0;
  const bool ring = worker_ring_valid_.load(std::memory_order_acquire) && worker_constant_ring_.buffer;
  if (!ring) return no(kRnRing);
  s.run_src.resize(offered);
  for (uint32_t n = 0; n < offered; ++n) {
    const uint32_t di = first_follower + n;
    const quest_ndp::NdpDraw& d = g_ndp_frame_draws[di];
    const QuestSdcRunMember& rm = e.m[n];
    const Src& fs = g_sdc_memo_frame[di];
    if (fs.item != rm.item || fs.fp != rm.fp) return no(kRnNew);
    if (!((d.flags & quest_ndp::kFlagRing) && d.vs_off && d.ps_off && d.ring_serial == recording_ring_serial_))
      return no(kRnRing);
    const NativeCommand* src = nullptr;
    bool src_none = false;
    if (tex) src = NdpBindSourceOf(di, src_none);
    if (src_none) return no(kRnBind);
    const NativeCommand& bs = src ? *src : opener;
    if (!bs.bindings_prepared || bs.failed_texture_mask || bs.descriptor_page != head.descriptor_page ||
        bs.descriptor_page >= native_descriptor_pages_.size() || bs.descriptor_copy != active_descriptor_copy_)
      return no(kRnBind);
    if (native_descriptor_paging_) {
      const NativeDescriptorPage& page = native_descriptor_pages_[bs.descriptor_page];
      if (page.frame_epoch != bs.image_descriptor_epoch ||
          bs.descriptor_page % NativeFrameContextRing::kSlotCount != active_frame_slot_)
        return no(kRnBind);
    }
    if ((uint64_t(bs.descriptor_page) << 32 | uint32_t(bs.descriptor_copy)) != exp_page) return no(kRnBind);
    if (&bs != &head_source && (bs.image_descriptor_epoch != head_source.image_descriptor_epoch ||
                                bs.sampler_descriptor_epoch != head_source.sampler_descriptor_epoch ||
                                bs.cached_descriptor_epoch != head_source.cached_descriptor_epoch))
      return no(kRnBind);
    if (d.count != rm.icount) return no(kRnBind);
    const auto [window, q] = run.slots[size_t(n) + 1];
    if (uint64_t(window) + kNdAfRingWindowBytes > nd_window_ring_.capacity ||
        kNdAfWinRecords + (uint64_t(q) + 1) * f.list.size() * 16 > kNdAfRingWindowBytes || q >= 4096 || rm.j >= 65536 ||
        !rm.icount)
      return no(kRnWindow);
    s.run_src[n] = &bs;
  }
  // Its blocks are alive (a block id is never given twice; a block without its allocation refuses). After an
  // eviction anywhere in the cache every member's place is read again: the same key, the same ranges.
  for (const uint64_t id : e.blocks) {
    const auto blk = b.cache.blocks.find(id);
    if (blk == b.cache.blocks.end() || !b.allocs.count(blk->second.alloc)) return no(kRnEpoch);
    if (revalidate) {
      const NdAfBlock& k = blk->second;
      for (uint32_t n = 0; n < offered; ++n) {
        const QuestSdcRunMember& rm = e.m[n];
        if (rm.block != id) continue;
        if (rm.j >= k.keys.size() || k.keys[rm.j] != rm.key || rm.j >= k.icount.size() || k.icount[rm.j] != rm.icount ||
            k.ibase[rm.j] != rm.ibase || k.vbase[rm.j] != rm.vbase || k.vcount[rm.j] != rm.vcount)
          return no(kRnEpoch);
      }
    }
  }
  if (revalidate) {
    const_cast<QuestSdcRunEntry&>(e).evict_epoch = b.cache.evict_epoch;
    ++c.run_reval;
  }
  for (const uint64_t id : e.blocks) {
    NdAfBlock& k = b.cache.blocks.at(id);
    k.last_use = b.cache.frame;
    k.gpu_last_use = std::max(k.gpu_last_use, b.cache.stamp);
  }
  for (uint32_t n = 0; n < offered; ++n) {
    const QuestSdcRunMember& rm = e.m[n];
    const NativeCommand& bs = *static_cast<const NativeCommand*>(s.run_src[n]);
    const auto [window, q] = run.slots[size_t(n) + 1];
    NdAfMemberState::Member m;
    m.command = &carrier;
    m.m.block = rm.block;
    m.m.j = rm.j;
    m.m.window = window;
    m.m.q = q;
    m.m.ibase = rm.ibase;
    m.m.icount = rm.icount;
    m.m.stencil = rm.stencil;
    m.vbase = rm.vbase;
    m.vcount = rm.vcount;
    NdAfLshSlotsLite(nd_window_ring_.mapping + window, q, f.list, bs, rm.lod.data());
    NdAfMemberState::NativeCopy nc;
    nc.views = bs.quest_sampled_views;
    nc.ps = static_cast<const NativeShader*>(rm.ps);
    nc.icount = rm.icount;
    m.native = uint32_t(run.native_copies.size());
    run.native_copies.push_back(nc);
    run.members.push_back(m);
  }
  run.next = size_t(offered) + 1;
  ++c.run_hit;
  c.run_hit_members += offered;
  return true;
}

// The member-by-member proof proved every offered follower: the run is remembered (and, when an entry of this
// signature exists -- a recheck frame --, compared with it first).
void Gta4NativeGraphicsSystem::SdcRunLearn(const void* look_in, uint32_t first_follower, uint32_t offered) {
  using namespace quest_sdc_memo;
  const QuestSdcRunLook& look = *static_cast<const QuestSdcRunLook*>(look_in);
  QuestSdcSoloState& s = *g_sdc_solo;
  SoloCounts& c = s.c;
  const NdAfMemberState::Run& run = nd_af_mp_->run;
  NdAfBlockState& b = *nd_af_block_;
  if (!look.sig || run.members.size() != size_t(offered) + 1 || s.runs.empty()) return;
  std::vector<QuestSdcRunMember> members(offered);
  std::vector<uint64_t> blocks;
  bool all_depth_rw = true;
  for (uint32_t n = 0; n < offered; ++n) {
    const NdAfMemberState::Member& m = run.members[size_t(n) + 1];
    const Src& fs = g_sdc_memo_frame[first_follower + n];
    const Entry* const me = g_sdc_memo->table.Peek(fs.item);
    const auto blk = b.cache.blocks.find(m.m.block);
    if (!me || me->fp != fs.fp || blk == b.cache.blocks.end() || m.m.j >= blk->second.keys.size()) return;
    QuestSdcRunMember& rm = members[n];
    rm.item = fs.item;
    rm.fp = fs.fp;
    rm.key = blk->second.keys[m.m.j];
    rm.block = m.m.block;
    rm.j = m.m.j;
    rm.ibase = m.m.ibase;
    rm.icount = m.m.icount;
    rm.vbase = m.vbase;
    rm.vcount = m.vcount;
    rm.stencil = m.m.stencil;
    rm.lod = me->out.lod;
    rm.ps = me->out.ps;
    all_depth_rw = all_depth_rw && me->out.depth_rw != 0;
    if (std::find(blocks.begin(), blocks.end(), rm.block) == blocks.end()) blocks.push_back(rm.block);
  }
  QuestSdcRunEntry& e = s.runs[size_t(look.sig % kQuestSdcRunEntries)];
  if (look.entry == &e && e.m.size() == offered) {
    // The recheck frame's result against the entry: a moved position with the same geometry key is no difference.
    ++c.run_cmp;
    bool bad = false, moved = false;
    for (uint32_t n = 0; n < offered; ++n) {
      const QuestSdcRunMember& a = e.m[n];
      const QuestSdcRunMember& x = members[n];
      if (a.icount != x.icount || a.stencil != x.stencil || a.lod != x.lod || a.ps != x.ps)
        bad = true;
      else if (a.key != x.key || a.block != x.block || a.j != x.j)
        moved = true;  // (another position, or the key's vertex-cache flag relearned: the same draw of the item)
      else if (a.ibase != x.ibase || a.vbase != x.vbase || a.vcount != x.vcount) bad = true;
    }
    if (bad) {
      ++c.run_bad;
      if (s.bad_logs++ < 8)
        NdLog(fmt::format("sdc-solo RUN DIFF f={} sig={:x} n={}", diagnostic_submitted_frame_, look.sig, offered));
    } else if (moved) {
      ++c.run_moved;
    }
  }
  e.sig = look.sig;
  e.ctx = look.ctx;
  e.head_fp = look.head_fp;
  e.evict_epoch = b.cache.evict_epoch;
  e.memo_epoch = g_sdc_memo->table.Epoch();
  e.n = offered;
  e.all_depth_rw = all_depth_rw;
  e.m = std::move(members);
  e.blocks = std::move(blocks);
  ++c.run_learn;
}

// Step 5b (kModeLean), the fast single path right before a solo's draw (every test of that path passed: quiet frame,
// no due, its target resolved and equal to the open scope's, the window / skip / off hooks without an act): its key
// is noted for the scope, with the context its target gives.
void Gta4NativeGraphicsSystem::SdcLeanNote(const quest_ndp::NdpDraw& d, const NativeRenderingTarget& target) {
  if (!g_sdc_memo || !g_sdc_memo->globals) return;
  const uint64_t phase = uint64_t(d.phase) | uint64_t(d.phase_object) << 8;
  for (const SdcLeanKey& k : sdc_lean_keys_)
    if (k.scope == sdc_scope_serial_ && k.targets == d.targets && k.fixed == d.fixed && k.ps == d.ps &&
        k.phase == phase)
      return;
  SdcLeanKey& k = sdc_lean_keys_[sdc_lean_next_++ % sdc_lean_keys_.size()];
  k.targets = d.targets;
  k.fixed = d.fixed;
  k.ps = d.ps;
  k.phase = phase;
  k.scope = sdc_scope_serial_;
  k.ctx = QuestSdcSoloCtx(g_sdc_memo->globals, target);
}

// Step 5b: a solo of a G carrier before its view is filled (the record loop tested: a quiet frame, the frame's GFAST
// gate and NdpGFastOk, no O-CL-G sample, a binding source, a scope open without a pending clear). True = drawn from
// its item; the caller does the fast path's bookkeeping. `bind`: the binding source (a holder or the opener).
bool Gta4NativeGraphicsSystem::SdcLeanTry(VkCommandBuffer command_buffer, uint32_t di, const quest_ndp::NdpDraw& d,
                                          const NativeCommand& bind, bool ring_ok, size_t ci,
                                          const NativeRenderingTarget& active) {
  using namespace quest_sdc_memo;
  if (!g_sdc_solo) return false;
  SoloCounts& c = g_sdc_solo->c;
  ++c.lean_try;
  const uint64_t phase = uint64_t(d.phase) | uint64_t(d.phase_object) << 8;
  const auto is = [&](const SdcLeanKey& k) {
    return k.scope == sdc_scope_serial_ && k.targets == d.targets && k.fixed == d.fixed && k.ps == d.ps &&
           k.phase == phase;
  };
  const SdcLeanKey* key = is(sdc_lean_keys_[sdc_lean_mru_]) ? &sdc_lean_keys_[sdc_lean_mru_] : nullptr;
  for (uint32_t i = 0; !key && i < sdc_lean_keys_.size(); ++i)
    if (is(sdc_lean_keys_[i])) {
      key = &sdc_lean_keys_[i];
      sdc_lean_mru_ = i;
    }
  if (!key) {
    ++c.lean_no[kLqKey];
    return false;
  }
  if (nd_af_live_open_ || (nd_af_mp_ && nd_af_mp_->run.open)) {
    ++c.lean_no[kLqOpen];
    return false;
  }
  // The record and its declaration object, as NdpFillView needs them (stale: the fast path's own skip), and a view
  // object for the pure due predicates (they read its address only).
  const QuestLeanDraw* const record = NdpRecordOf(d);
  if (!record || !NdpDeclKeep(d) || !ndp_view_[0]) {
    ++c.lean_no[kLqGate];
    return false;
  }
  const NativeFixedFunctionState& fixed = record->fixed->state;
  const bool d3 = nd_r3_chain_frame_ && nd_r3_chain_ && (nd_r3_chain_->d3.pending || nd_r3_chain_->d3.compare_due);
  if (d3 || NdpWalkDue(ci, ndp_view_[0].get(), fixed.depth_enable && fixed.depth_write_enable)) {
    ++c.lean_no[kLqDue];
    return false;
  }
  return SdcSoloBefore(command_buffer, di, d, bind, active, ring_ok, ci, 0, bind, bind, nullptr, &bind, key->ctx);
}

// NdAfLiveDraw's lone branch, inside the old body's RecordIndexedPrimitive of a solo's view (its stock binds are done,
// the feed noted its sources): the head facts of this draw -- compared with the decision, then learned.
void Gta4NativeGraphicsSystem::SdcSoloLearn(const NativeCommand& view, const NativeRenderingTarget& target,
                                            VkPipeline pipeline) {
  using namespace quest_sdc_memo;
  QuestSdcSoloCur& cur = *static_cast<QuestSdcSoloCur*>(sdc_solo_cur_);
  if (!cur.on || cur.seen || ndp_view_cmd_ != &view || !g_sdc_solo) return;
  cur.seen = true;
  if (!cur.learn) return;
  QuestSdcSoloState& s = *g_sdc_solo;
  SoloCounts& c = s.c;
  const uint32_t frame = uint32_t(SdcItemFrame());
  HeadOut h;
  // A draw that teaches nothing leaves an entry without a member pipeline: not tried again before its recheck.
  const auto fail = [&](SoloLearnNo why) {
    ++c.learn_no[why];
    if (cur.decided) {  // the decision named a head the old body does not have now
      ++c.cmp;
      ++c.bad[kHPipe];
    }
    s.table.Learn(cur.item, cur.fp, cur.ctx, frame, HeadOut{});
  };
  NdAfMemberState& mp = *nd_af_mp_;
  NdAfBlockState& b = *nd_af_block_;
  const NdAfMemberState::Entry* const entry =
      mp.note.command == &view && mp.note.base == pipeline ? mp.note.entry : nullptr;
  if (!entry || entry->status != kNdAfMpReady || !entry->member || !entry->family || entry->family->session_off ||
      !(entry->family->mask_bits & REXCVAR_GET(gta4_quest_nd_runs_family) & ~kNdAfFamilyShadow) ||
      !view.pipeline_state)
    return fail(kLnEntry);
  if (b.run.empty() || b.member_command != &view || b.run.back().why != kNdAfWhyOk) return fail(kLnFeed);
  const uint32_t stream = b.run.back().stream;
  const uint32_t id_binding = NdAfIdBindingOf(*view.pipeline_state);
  if (id_binding == UINT32_MAX || stream >= kNdAfMaxIdBinding) return fail(kLnEntry);
  const uint32_t slot = active_frame_slot_;
  if (ubo_bound_layout_ != pipeline_layout_ || slot >= worker_ring_ubo_sets_.size() || !worker_ring_ubo_sets_[slot] ||
      ubo_bound_set_ != worker_ring_ubo_sets_[slot] || ubo_bound_offsets_[1] != cur.ps_off)
    return fail(kLnRing);
  // (The stock draw also pushes the three constant buffers' addresses. The issue does not: with the ring set bound --
  // checked above -- constants reach the shaders through set 2 only, and a member pipeline never reads the pushed
  // addresses: every A-full run draws its members under the HEAD's push constants.)
  const auto& cache = native_draw_state_cache_;
  if (!cache.last_stencil() || !cache.last_viewport() || !cache.last_scissor() || !cache.last_depth_bias() ||
      !cache.last_blend_constants())
    return fail(kLnState);
  // Its record list is the family's (the walk's kGWhyList rule; the worker wrote the record with its own list).
  const NativeShader* vs = view.pipeline_state->vertex_shader_resource;
  const NativeShader* ps = view.pipeline_state->pixel_shader_resource;
  const NdAfFam& fam = *entry->family;
  {
    bool same = vs != nullptr;
    if (same) {
      const uint64_t shared_regs = (vs->nd_shared_regs[0] | (ps ? ps->nd_shared_regs[0] : 0)) & kNdLshMask;
      const std::vector<NdAfSlotSrc> list =
          NdAfRecordList(ps ? ps->nd_read_regs : std::array<uint64_t, 4>{}, cur.v_ps, shared_regs);
      same = list.size() == fam.list.size();
      for (size_t i = 0; same && i < list.size(); ++i)
        same = list[i].bank == fam.list[i].bank && list[i].reg == fam.list[i].reg;
    }
    if (!same) return fail(kLnList);
  }
  // The LOD bias bits of its L_sh slots and its shared block outside L_sh.
  std::array<uint32_t, kShaderTextureCount> lod{};
  if (!NdSharedRest(view, target, nullptr, lod.data())) return fail(kLnShared);
  QuestSdcSoloShared block;
  if (!NdAfRunsShared(view, target, block.bytes.data())) return fail(kLnShared);
  std::memset(block.bytes.data(), 0, kNdShIndexEnd);
  std::memset(block.bytes.data() + kNdShBiasBegin, 0, kNdShBiasEnd - kNdShBiasBegin);
  block.id = XXH3_64bits(block.bytes.data(), block.bytes.size()) | 1u;
  bool known = false;
  for (const QuestSdcSoloShared& x : s.shared) known = known || x.id == block.id;
  if (!known) {
    if (s.shared.size() >= kQuestSdcSoloSharedMax) return fail(kLnShared);
    s.shared.push_back(block);
  }
  h.base = NativeVulkanHandleIdentity(pipeline);
  h.member = NativeVulkanHandleIdentity(entry->member);
  h.family = entry->family.get();
  h.stream = stream;
  h.id_binding = id_binding;
  h.list_n = uint32_t(fam.list.size());
  h.key = b.run.back().key;
  h.shared = block.id;
  h.stencil = *cache.last_stencil();
  h.viewport = *cache.last_viewport();
  h.scissor = *cache.last_scissor();
  h.depth_bias = *cache.last_depth_bias();
  h.blend = *cache.last_blend_constants();
  std::copy_n(lod.begin(), size_t(kShaderTextureCount), h.lod.begin());
  h.ps = ps;
  if (cur.decided) {
    uint32_t diff = HeadDiff(cur.out, h, size_t(kShaderTextureCount));
    // A key that moved: only by the vertex-cache flag (the range became ready, or left that state)? The draw's two
    // possible keys, from the proof's own key function with the flag forced.
    if ((diff & (1u << kHKey)) && view.index_buffer && view.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand) &&
        stream < kVertexStreamCount && view.vertex_buffers[stream]) {
      DrawIndexedPrimitiveCommand draw{};
      std::memcpy(&draw, view.bytes.data(), sizeof(draw));
      const auto key_with = [&](bool flag) {
        return NdAfMemberKeyOfCommand([](uint64_t hash, uint64_t value) { return NdMix(hash, value); }, view, stream,
                                      draw.start_index, draw.index_count, draw.base_vertex, flag,
                                      [](const NativeVertexCacheRange&) { return true; });
      };
      // (flag true with no range in the buffer's table gives the flagless key: then only one key exists)
      if (HeadVcOnly(cur.out.key, h.key, key_with(false), key_with(true)))
        diff = (diff & ~(1u << kHKey)) | 1u << kHVc;
    }
    ++c.cmp;
    if (!diff) ++c.cmp_ok;
    for (uint32_t k = 0; k < kHFieldCount; ++k)
      if (diff & (1u << k)) ++c.bad[k];
    if ((diff & kHeadBadMask) && s.bad_logs++ < 8)
      NdLog(fmt::format("sdc-solo DIFF f={} item={:x} fields=0x{:x} key={:x}/{:x} member={:x}/{:x} shared={:x}/{:x}",
                        diagnostic_submitted_frame_, cur.item, diff, cur.out.key, h.key, cur.out.member, h.member,
                        cur.out.shared, h.shared));
  }
  const int r = s.table.Learn(cur.item, cur.fp, cur.ctx, frame, h);
  if (r == 1) ++c.relearn;
  else ++c.learn;
  if (r == 2) ++c.evict;
}

// GFAST, after the solo's draw (the item's or the old body's).
void Gta4NativeGraphicsSystem::SdcSoloAfter(bool drawn) {
  if (!sdc_solo_cur_) return;
  QuestSdcSoloCur& cur = *static_cast<QuestSdcSoloCur*>(sdc_solo_cur_);
  sdc_solo_cur_ = nullptr;
  // The old body drew it: its feed member (NdAfBlockBeforeNative, just before) is planned even as a run of one.
  // (a solo without a window -- no record list: no member family -- can never be drawn from a block: not planned)
  if (!drawn && cur.window != UINT32_MAX && nd_af_block_ && nd_af_block_->member_command &&
      !nd_af_block_->run.empty())
    nd_af_block_->sdc_lone = true;
  if (!drawn && cur.t0 && g_sdc_solo) [[unlikely]] {
    g_sdc_solo->c.rip_ns += QcpuNowNs() - cur.t0;
    ++g_sdc_solo->c.rip_timed;
  }
}

