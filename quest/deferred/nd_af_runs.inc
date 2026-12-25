// R7 v2 A-full, step S9:
// the run path in SHADOW.
// Part of quest/deferred (included by graphics_system.cpp inside rex::graphics::gta4_native
// after nd_af_block.inc); the std-only parts are nd_af_runs_plan.h (host test
// nd_af_runs_tests.cpp). Nothing here changes a visible draw: with gta4_quest_nd_runs 1 the old
// path records every draw as before; the run path exists for the oracles only. (S10: with 2 the
// live path of nd_af_member.inc draws the runs these predictions describe.) gta4_quest_nd_runs 0: the worker hook tests
// one cvar, the recorder hooks one bool.
//
// WORKER (NdAfWorkerWrite, first line of WriteWorkerRingConstants for old-path draws and,
// NdAfWorkerWriteLean right after each lean expansion in RenderWorkerMain -- the expansions never
// reach WriteWorkerRingConstants and are the only draws with NdCmd masks; render worker thread,
// command order; banks from materialized bytes or the lean host ring copy, NdAfBankFrom): needs the record ring (gta4_quest_nd_af_layout=1 at launch, nd_af_window.inc). For
// every draw: NdFactsOf; the draw LINKS to the previous draw the worker saw when items 1-5 of
// hold (NdRunLinkFail with kNdKeyAfullX, items 6-8 neutralised: they are the
// recorder's) and both are A-full-X family (bit 2). nd_af_runs_plan.h NdAfWorkerStep places
// windows in the record-ring segment of the worker ring's current segment (worker_ring_segment_,
// same reuse rule); the worker writes the prefix (VS bank of the window's first member, host
// order, swapped from the version's materialized bytes as WriteWorkerRingConstants does), the VS
// and PS slots of every record (L = NdAfRecordList: c0..c11, PS registers in V_ps, shared
// registers of L_sh) and the header {nwin - 1}. A placed draw gets nd_cmd.window_offset (ring
// offset of its window), nd_cmd.record_k (slot) and nd_cmd.eye_serial = the ring serial (the V1
// field is unused; it marks the stamp as this ring frame's: commands are pooled). The window's
// first member, when it opened by a link, is not stamped: it is slot 0 of the window its
// successor names with record_k 1.
//
// RECORDER (NdAfRunsBeforeDraw from NdBeforeDraw, after nd_af_block.inc's title-order feed):
// where the feed starts a run (an observed head), the recorder PREDICTS the run the live path
// would issue there by looking ahead over current_frame_ (link items 1-9 with the
// head's target, the census breaks, the worker's window continuity: each member in the window
// of the previous one at the next slot, or slot 0 of a new chunk). It writes the members'
// shared slots (L_sh, FillNativeSharedConstants as BindCommonDrawState uploads them). When the
// feed ends the observed run (NdAfRunsObserved), the prediction is compared:
//   O-R decisions: equal / long (prediction longer than the observed run: the live path would
//   draw a member the old path draws apart -- with an occlusion query open, merged, ...: must
//   be 0 for live use, logged with the observed end reason) / short (benign: more packets;
//   logged with the prediction's stop reason).
//   O-R bytes (every gta4_quest_nd_runs_or-th frame, 0 = every frame): for every member of the prediction, the window
//   bytes the nd-VS / nd-PS would read against the member's own banks (host order from the materialized versions):
//   header >= slot; every record slot equals the member's register (VS / PS / shared); every VS register the family
//   reads outside
//   c0..c11 equals the window prefix; every PS register read outside L_ps equals the run head's
//   (the run binds the head's PS bank); the shared bytes outside L_sh equal the head's (bytes
//   rest hash, nd_af_shared.inc); and once per run the materialized c0..c11 of the head equal the
//   worker ring's copy the old path binds (src: the two writers agree on the source).
// O-G alt 2 (nd_og_oracle.inc NdOgAltBegin -> NdAfRunsOgBegin): the replay of the eye G-buffer
// into the scratch twins draws every member the feed placed in a block FROM ITS BLOCK (S8:
// block VB at the stream's binding, IB' with its uint16 / uint32 type, DrawIndexed(icount_j, 1,
// ibase_j, 0, 0)) with the old pipeline and the member's own constants (RecordIndexedPrimitive
// hook, NdAfRunsReplayDraw); RT0..RT2, depth and stencil must be bit-exact against the real
// images in both eyes. This proves the blocks (VB copy, IB' remap, index type, first index) and
// the per-member segment arguments on the GPU through the tape; it does NOT exercise nd-VS /
// nd-PS, windows, firstInstance or NonUniform: those need the member pipelines (S10).
// The stock VS cannot draw a merged segment (all members would read the head's c0..c11).
// O-VS: not implemented (needs the member SPIR-V of nd_spirv_member.h compiled into pipelines).
// LEAN (gta4_quest_nd_runs_lean, nd_af_lean.h): bit 1 on live frames (nd_runs >= 2) O-R only on sampled frames
// (gta4_quest_nd_runs_or 0 = never) and, off them, no shared-bytes hash in the look-ahead and no
// prediction-time L_sh writes (NdAfLiveAccept writes them); bit 2 the look-ahead and the feed share
// one facts cache (nd_af_lean.inc g_nd_af_facts, epoch-stamped); bit 8 the worker takes the family
// bit before the run key's hashes (NdFactsOf(command, false)) and hashes A-full X draws only.
//
// Logcat GTA4ND:
//   af-runs ready window=<on|off: reason>                                     once
//   af-runs frames=<n> heads_pf= members_pf= pred: eq= long= short= cmp_skip= long_why=<..>
//     short_why=<..> | worker: windows_pf= records_pf= chunks= full= closes= nolist= seen_pf=
//     lean_pf= afx_pf= nobank= links_pf= state=<on|none: the worker hook never ran> |
//     or: frames= members= regs= diffs= hdr= vs= ps= sh= prefix= ps_rest= sh_rest= src=
//     nomat= | og: replay_draws= | cmd_other=                                 every 300 frames
//   af-runs or-diff f=<frame> head=<cmd> member=<cmd> q=<slot> class=<..> ... (first 16)
REXCVAR_DEFINE_UINT32(gta4_quest_nd_runs_or, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S9 O-R bytes: check the record windows of the predicted "
                      "runs every N-th frame (0 = every frame while gta4_quest_nd_runs >= 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// A-full per-frame scratch without allocations. 1: the look-ahead's member / slot lists
// (NdAfRunsBeforeDraw) and the head issue's skip lists (nd_af_head.inc) reuse vectors kept across
// frames, and pred_runs is a flat table indexed by the head's command index (entries and their
// vectors reused) instead of an unordered_map node per head per frame; same predictions, same
// lookups. 0: the per-head vectors and the map as before. Latched per frame.
REXCVAR_DEFINE_UINT32(gta4_quest_af_scratch, 1, "GTA IV/Graphics/Native Renderer",
                      "A-full scratch reuse: 1 = look-ahead / head-issue vectors kept across frames "
                      "and pred_runs as a flat table by command index; 0 = per-head vectors and the map")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_af_runs_plan.h"

namespace {
bool g_nd_af_scratch = true;  // gta4_quest_af_scratch, latched in NdAfRunsLatch
constexpr uint32_t kNdAfRunsLogFrames = 300;
enum : uint8_t {
  kNdAfStopNone,
  kNdAfStopCmd,     // a census break command (handoff, clear, resolve, texture lock, temporal)
  kNdAfStopClass,   // not a G-buffer draw for the head's target
  kNdAfStopLink,    // NdRunLinkFail (link_why)
  kNdAfStopWindow,  // not in the window of the previous member at the next slot / a new chunk
  kNdAfStopEnd,     // frame end
  kNdAfStopCount
};
constexpr const char* kNdAfStopNames[kNdAfStopCount] = {"none", "cmd", "class", "link", "window", "end"};
}  // namespace

struct Gta4NativeGraphicsSystem::NdAfWorkerState {
  NdAfWorkerWindow win;
  bool prev_ok = false;
  uint32_t prev_serial = 0;  // A link never crosses a ring frame (the head would be stale)
  NdDrawFacts prev{};
  NdAfBankSrc prev_vs, prev_ps;  // Materialized (guest) or lean ring copy (host)
  const std::vector<NdAfSlotSrc>* prev_list = nullptr;
  std::unordered_map<uint64_t, std::vector<NdAfSlotSrc>> lists;  // (vs, ps) hashes -> L
  // Lean bit 128: the last list looked up (its (vs, ps) key); lists are never erased.
  uint64_t lite_list_key = 0;
  const std::vector<NdAfSlotSrc>* lite_list = nullptr;
  std::atomic<uint64_t> windows{0}, records{0}, chunks{0}, full{0}, closes{0}, nolist{0};
  // diagnostics: draws the hook saw (lean: through NdAfWorkerWriteLean), A-full X draws,
  // A-full X draws without a bank source, links.
  std::atomic<uint64_t> seen{0}, lean{0}, afx{0}, nobank{0}, links{0};
};

// The shared commit's inputs / outputs (NdAfWorkerCommit) and the native record writer's (NdAfRecordWrite).
// Exactly one stamp sink: `command` (a NativeCommand: the real writer's draws) or `draw`.
namespace {
struct NdAfCommit {
  const NdDrawFacts* f = nullptr;
  NdAfBankSrc* vs = nullptr;  // moved into the writer's prev_vs / prev_ps
  NdAfBankSrc* ps = nullptr;
  const std::vector<NdAfSlotSrc>* list = nullptr;
  bool link = false, cur_ok = false, lite = false, lean = false;
  uint32_t serial = 0, cpu_level = 0;
  void* command = nullptr;             // NativeCommand* (the command sink)
  quest_ndp::NdpDraw* draw = nullptr;  // the native draw sink
  NdAfWorkerPlace p{};                 // out: the step
  uint32_t offset = UINT32_MAX;        // out: the window's ring offset (placed)
};
struct NdAfRecWrite {
  // in: the record-made decision (LaneRecDecision of the record on this writer)
  const NdDrawFacts* f = nullptr;
  NdAfBankSrc* vs = nullptr;
  NdAfBankSrc* ps = nullptr;
  bool has_ps = false;
  const std::vector<NdAfSlotSrc>* list = nullptr;
  uint64_t list_key = 0;
  bool link = false, cur_ok = false;
  NdAfWorkerPlace expect{};             // the decision's step (on a copy of this cursor)
  quest_ndp::NdpDraw* draw = nullptr;   // the stamp sink
  // out
  bool committed = false;               // the shared commit ran (the writer's decision exists: NdpAfTap's input)
  bool written = false;                 // placed and stamped
  bool step_x = false;                  // the commit's step != the decision's (must 0)
  NdAfWorkerPlace p{};
};
}  // namespace

struct Gta4NativeGraphicsSystem::NdAfRunsState {
  bool window_on = false, logged_ready = false;
  // Per frame: facts of the commands the predictions looked at (index -> facts; valid flag).
  struct Fact {
    bool valid = false;
    NdDrawFacts f{};
    uint64_t bytes_rest = 0;
  };
  std::vector<Fact> facts;
  uint64_t facts_target = 0;  // the target `facts` were taken with (signature)
  // The prediction at the current observed head.
  const NativeCommand* pred_head = nullptr;
  uint32_t pred_n = 0;
  uint8_t pred_stop = kNdAfStopNone, pred_link = 0;
  bool or_frame = false;
  bool lean_or = false;  // Lean bit 1 on a live frame (gta4_quest_nd_runs >= 2)
  uint32_t or_counter = 0;
  // Log window.
  uint64_t frames = 0, heads = 0, members = 0, cmp[kNdAfCmpCount] = {}, cmp_skip = 0;
  std::array<uint64_t, 16> long_why{};  // observed end reason (nd_af_block.inc kNdAfEnd*)
  std::array<uint64_t, kNdAfStopCount> short_why{};
  std::array<uint64_t, kNdLinkCount> short_link{};
  uint64_t or_frames = 0, nomat = 0, src = 0, cmd_other = 0, replay = 0;
  NdAfOrCounts orc{};
  uint64_t w_windows = 0, w_records = 0, w_chunks = 0, w_full = 0, w_closes = 0, w_nolist = 0;
  uint64_t w_seen = 0, w_lean = 0, w_afx = 0, w_nobank = 0, w_links = 0;
  uint32_t diff_logs = 0;
  // S10 (nd_af_member.inc): this frame's predictions by head -- the members and their window
  // slots -- for the live run path and the O-G alt 3 replay.
  struct PredRun {
    std::vector<const NativeCommand*> members;
    std::vector<std::pair<uint32_t, uint32_t>> slots;  // window ring offset, slot q
    bool shadow = false;  // A run of the sun shadow scope (nd_af_shadow.inc)
    bool refl = false;    // REFL: a run of a reflection capture (nd_af_refl.inc)
    // gta4_quest_c bit 16384 with gta4_quest_c_g bit 2: per member, a NATIVE item (the sub-th native of the G carrier
    // `members[k]`, with the link items 6-8 its proof must meet) or a command (sub UINT32_MAX); empty: every member
    // is a command (every value without 16384).
    std::vector<NdAfPredNative> nat;
  };
  // pred_runs keeps the map's reader interface (nd_af_member.inc: find(&head) / end() / empty(),
  // `found->second` = the PredRun) over two stores, chosen per frame: flat (gta4_quest_af_scratch
  // 1): entries in `pool` (reused with their vectors' capacity, stable addresses), `slot_of[command
  // index]` = 1 + pool position. find(c) takes the record loop's index (nd_e9_index_,
  // NdObserveCommand): when current_frame_[index] IS c, slot_of[index] answers alone (a command lies
  // at one index, so it is the only place its key can be); otherwise (a replay, a stale index) and
  // after an index collision (never: one command per index per frame) every entry of the frame is
  // compared -- the same key set as the map. map (0): the unordered_map as before.
  struct PredEntry {
    const NativeCommand* first = nullptr;  // the head (the map's key)
    PredRun second;
    size_t index = 0;  // the head's command index (flat)
  };
  struct PredRuns {
    bool flat = true;
    // find always scans: an index got a second head this frame, or the entries are a past frame's
    bool collided = false;
    std::unordered_map<const NativeCommand*, PredEntry> map;
    std::deque<PredEntry> pool;  // [0, used) this frame's entries
    size_t used = 0;
    std::vector<uint32_t> slot_of;  // command index -> 1 + pool position, 0 = none
    const size_t* index_hint = nullptr;                       // &nd_e9_index_
    const NativeOwnedCommands<NativeCommand>* frame = nullptr;  // &current_frame_
    // The map's operator[]: the entry of `head` (command index `index`), a fresh PredRun if new.
    PredRun& At(const NativeCommand* head, size_t index) {
      if (!flat) {
        PredEntry& e = map[head];
        e.first = head;
        e.index = index;
        return e.second;
      }
      if (index >= slot_of.size()) slot_of.resize(std::max(index + 1, frame ? frame->size() : size_t(0)), 0u);
      uint32_t& slot = slot_of[index];
      if (slot) {
        if (pool[slot - 1].first == head) return pool[slot - 1].second;
        collided = true;  // keep the other key reachable (scan)
      }
      if (used == pool.size()) pool.emplace_back();
      PredEntry& e = pool[used++];
      e.first = head;
      e.index = index;
      e.second.members.clear();
      e.second.slots.clear();
      e.second.shadow = false;
      e.second.refl = false;
      slot = uint32_t(used);
      return e.second;
    }
    PredEntry* find(const NativeCommand* c) {
      if (!flat) {
        const auto it = map.find(c);
        return it == map.end() ? nullptr : &it->second;
      }
      if (!used) return nullptr;
      if (!collided && index_hint && frame) {
        const size_t i = *index_hint;
        if (i < frame->size() && &(*frame)[i] == c) {
          const uint32_t slot = i < slot_of.size() ? slot_of[i] : 0u;
          return slot && pool[slot - 1].first == c ? &pool[slot - 1] : nullptr;
        }
      }
      for (size_t k = 0; k < used; ++k)
        if (pool[k].first == c) return &pool[k];
      return nullptr;
    }
    PredEntry* end() const { return nullptr; }
    bool empty() const { return flat ? used == 0 : map.empty(); }
    void clear() {
      map.clear();
      for (size_t k = 0; k < used; ++k)
        if (pool[k].index < slot_of.size()) slot_of[pool[k].index] = 0;
      used = 0;
      collided = false;
    }
  };
  PredRuns pred_runs;
  // NdAfRunsBeforeDraw's look-ahead lists (gta4_quest_af_scratch 1).
  std::vector<size_t> la_members;
  std::vector<std::pair<uint32_t, uint32_t>> la_slots;
  std::vector<NdAfPredNative> la_nat;  // The look-ahead's native items (empty without them)
};

namespace {
// The uploaded bytes of a constant version as the worker ring holds them (nd_af_runs_plan.h
// NdAfBankFrom): materialized guest bytes, or a lean expansion's host ring copy; no source when
// neither covers them.
template <typename Version, typename Shader>
NdAfBankSrc NdAfBankOf(const std::shared_ptr<const Version>& v, const Shader* shader, size_t bank,
                       bool partial) {
  if (!v) return {};
  return NdAfBankFrom(v.get(), partial ? NativeConstantUploadPrefix(shader, bank) : uint32_t(bank));
}
}  // namespace

// ---------------------------------------------------------------------------------- worker --
void Gta4NativeGraphicsSystem::NdAfWorkerWrite(NativeCommand& command, const NativeShader* vertex_shader,
                                               const NativeShader* pixel_shader) {
  NdAfCpuNoteWorkerThread();  // (nd_af_cpu.inc): the thread whose CPU clock the latch reads
  // Track C C-1 live O-CL (quest/ndp/ndp.inc NdpAfLiveBreak; off: one bool): the first decision after a mirrored group
  // starts a new chain.
  if (ndp_af_break_ && !ndp_af_mirror_) [[unlikely]] NdpAfLiveBreak();
  // nd_rec1.h NdRec1Handoff, gta4_quest_m46 bit 1: the facts this call knows go to retain_assembled of the
  // same command. Cleared first (an early exit below must not leave an older command's facts behind),
  // published at the exits that know them; the dyn_m0 latch NdFactsOf reads is taken here and must be
  // unchanged at the exit (else only `moved` is published: the record gets Moved, the check excuses its
  // missing Seen and the next draw's link).
  NdRec1Handoff* const rec1 = g_nd_rec1_wk_on ? &g_nd_rec1_af : nullptr;
  const bool rec1_m0 = rec1 && g_nd_afx_dyn_m0.load(std::memory_order_relaxed);
  // A5 F2 (gta4_quest_m46 bit 2): the hand-off also carries the facts line (nd_rec1.h NdRec1FactsFrom) -- `f`
  // with the run-key hashes (rec2_hashed), the worker-time isolation.
  const bool rec2 = rec1 && g_nd_rec2_wk_on;
  bool rec2_hashed = false;
  if (rec1) [[unlikely]] rec1->cmd = nullptr;
  if (!REXCVAR_GET(gta4_quest_nd_runs) || !worker_ring_valid_.load(std::memory_order_acquire))
      [[likely]] {
    if (nd_af_worker_) {
      nd_af_worker_->prev_ok = false;
      ++lane_w_resets_;  // quest/lane/lane_writer.inc LanePrevValid: `seen` did not move
    }
    return;
  }
  const uint32_t cpu_level = g_nd_af_cpu_level_w.load(std::memory_order_relaxed);
  NdAfCpuWScope timer(kAfcWWrite, cpu_level);
  // Lean bit 8 (nd_af_lean.h): the family bit first, the run key's hashes only for A-full X draws
  // (only they can link or be placed); counters published only when they moved.
  // lean bit 128 (nd_af_lite.h, WORKER LITE; implies bit 8): a draw that is not A-full X never
  // takes the ring lock (it touches no ring byte: only the worker's own cursor -- the open window
  // closes, as below -- and its command's stamp); counters are single-writer stores; the run-key
  // hashes come from the exact memo (texset not computed: the A-full X link never reads it); L is
  // looked up once per (VS, PS) change; records / prefix are written from the banks.
  const uint32_t lean_bits = g_nd_af_lean_w.load(std::memory_order_relaxed);
  const bool lite = (lean_bits & kNdAfLeanWLite) != 0;
  const bool lean = lite || (lean_bits & kNdAfLeanWorker) != 0;
  const auto bump = [lite](std::atomic<uint64_t>& counter, uint64_t n = 1) {
    if (lite) NdAfBump(counter, n);
    else counter.fetch_add(n, std::memory_order_relaxed);
  };
  NdDrawFacts f;
  bool facts_done = false;
  bool rec1_core_memo = false, rec1_core_hit = false;  // NdAfLiteHashes(role 1) ran / hit
  const auto rec1_publish = [&](bool afx, bool link) {
    if (!rec1) [[likely]] return;
    rec1->cmd = &command;
    rec1->state = command.pipeline_state.get();
    rec1->serial = worker_ring_serial_;
    rec1->moved = g_nd_afx_dyn_m0.load(std::memory_order_relaxed) != rec1_m0;
    const bool facts = !rec1->moved;
    rec1->afx = facts && afx;
    rec1->link = facts && link;
    rec1->m0 = rec1_m0;
    rec1->core_memo = facts && rec1_core_memo;
    rec1->core_hit = facts && rec1_core_hit;
    rec1->vs_hash = f.vs_hash;
    rec1->ps_hash = f.ps_hash;
    rec1->prim = f.prim;
    rec1->facts_ok = facts && rec2;
    if (rec1->facts_ok) [[unlikely]]
      rec1->facts = NdRec1FactsFrom(f,
                                    command.temporal_instance || command.fire_trace || command.bulb_trace ||
                                        command.phone_trace || command.tv_trace,
                                    rec2_hashed);
  };
  // R11 R1 (gta4_quest_r112 bit 8; lite only): the facts are kept in the command for the recorder
  // (NdR112StoreFacts), stamped with the dyn_m0 latch NdFactsOf read (unchanged across the computation).
  const bool r112_store = lite && (g_r112_any.load(std::memory_order_relaxed) & quest_r112::kWorkerFacts);
  const bool r112_m0 = r112_store && g_nd_afx_dyn_m0.load(std::memory_order_relaxed);
  if (lite && nd_af_worker_) {
    {
      NdAfCpuWScope facts_timer(kAfcWFacts, cpu_level);
      f = NdFactsOf(command, false);
    }
    facts_done = true;
    if (!((f.family & 4u) && command.shader_state && vertex_shader)) {
      // quest/lane/lane_facts.inc, gta4_quest_lane bit 4: a lean expansion's run-key hashes from its record's
      // interns (exact memo keyed by intern ids), when anything below wants them.
      if (lane_w_rec_ && (rec2 || r112_store) && LaneWorkerHashes(command, f.target, f.core, f.ref)) [[unlikely]]
        rec2_hashed = true;
      // The run-key hashes of this draw too (the role-2 memo NdR112StoreFacts would use: the same values, computed
      // once for both) -- the look-ahead's link reason at a draw that is not A-full X reads them.
      if (rec2 && !rec2_hashed) [[unlikely]] {
        NdAfLiteHashes(command, f, 2);
        rec2_hashed = true;
      }
      if (r112_store) NdR112StoreFacts(command, f, rec2_hashed, r112_m0);
      // Not A-full X: no list, no bank, no link (cur_ok false below) -- the lock-free equivalent.
      // (The locked path returns before stepping when the window ring is absent; stepping here
      // only closes the cursor's window one draw earlier, before any placement: the same windows.)
      NdAfWorkerState& w = *nd_af_worker_;
      command.nd_cmd.window_offset = UINT32_MAX;
      command.nd_cmd.record_k = 0;
      command.nd_cmd.eye_serial = 0;
      const uint32_t serial = worker_ring_serial_;  // the worker's own field (AdvanceWorkerConstantRing)
      w.prev_serial = serial;
      NdAfBump(w.seen);
      const uint64_t closes = w.win.closes;
      NdAfWorkerStep(w.win, serial, false, 0);  // link false: only the serial reset / a close move
      // quest/lane/lane_writer.inc, gta4_quest_lane bits 1 / 8: this draw's decision.
      if (lane_w_real_on_) [[unlikely]] LaneWorkerRealPlace(false, false, false, false, 0, 0, 0, UINT32_MAX, nullptr, 0);
      if (w.win.closes != closes) NdAfBump(w.closes, w.win.closes - closes);
      w.prev_ok = false;
      w.prev = f;
      w.prev_vs = {};
      w.prev_ps = {};
      w.prev_list = nullptr;
      NdAfBump(g_nd_af_lite_counts.w_nolock);
      rec1_publish((f.family & 4u) != 0, false);
      return;
    }
  }
  // The window ring is created (NdAfInitWindowRing) and destroyed (NdAfWindowDestroy) under
  // worker_ring_mutex_, possibly while this thread runs (a recovery rebuild): every read of
  // nd_window_ring_ and every write into it happens under the same lock.
  NdAfCpuWScope lock_timer(kAfcWLock, cpu_level);
  std::lock_guard ring_lock(worker_ring_mutex_);
  lock_timer.Stop();
  if (!nd_window_ring_.mapping) {
    if (nd_af_worker_) {
      nd_af_worker_->prev_ok = false;
      ++lane_w_resets_;  // quest/lane/lane_writer.inc LanePrevValid: `seen` did not move
    }
    return;
  }
  if (!nd_af_worker_) {
    nd_af_worker_ = std::make_shared<NdAfWorkerState>();
    nd_af_worker_view_.store(nd_af_worker_.get(), std::memory_order_release);  // recorder's view
  }
  NdAfWorkerState& w = *nd_af_worker_;
  command.nd_cmd.window_offset = UINT32_MAX;
  command.nd_cmd.record_k = 0;
  command.nd_cmd.eye_serial = 0;
  const uint32_t serial = worker_ring_serial_;
  if (w.prev_serial != serial) w.prev_ok = false;  // The previous draw is another ring frame's
  w.prev_serial = serial;
  bump(w.seen);
  if (!facts_done) {
    NdAfCpuWScope facts_timer(kAfcWFacts, cpu_level);
    f = NdFactsOf(command, !lean);
    rec2_hashed = !lean;
    if (lean && (f.family & 4u)) {
      if (lite && lane_w_rec_ && !rec1 && LaneWorkerHashes(command, f.target, f.core, f.ref)) [[unlikely]] {
        // lane_facts.inc, bit 4: from the record's interns. Not while F1 runs (rec1): F1 would rebuild and
        // intern the role-1 core key from the command for every placed draw.
      } else if (lite) {  // (first draw of a session: the worker state did not exist before the lock)
        rec1_core_hit = NdAfLiteHashes(command, f, 1);
        if (rec1_core_hit) NdAfBump(g_nd_af_lite_counts.w_core_hit);
        else NdAfBump(g_nd_af_lite_counts.w_core_miss);
        rec1_core_memo = true;
      } else {
        f = NdFactsOf(command);  // nd_masks.inc: equal but for the hashes
      }
      rec2_hashed = true;
    }
  } else if (f.family & 4u) {
    NdAfCpuWScope facts_timer(kAfcWFacts, cpu_level);
    // quest/lane/lane_facts.inc, gta4_quest_lane bit 4: a lean expansion's target / core / ref from its record's
    // interns (an exact memo keyed by intern ids) instead of the command-keyed role-1 memo. Not while F1 runs
    // (rec1, gta4_quest_m46 bit 1): without the role-1 memo's key F1 would rebuild and intern the core key from
    // the command for every placed draw -- more work than today.
    const bool lane_served = lane_w_rec_ && !rec1 && LaneWorkerHashes(command, f.target, f.core, f.ref);
    if (!lane_served) [[likely]] {
      rec1_core_hit = NdAfLiteHashes(command, f, 1);
      if (rec1_core_hit) NdAfBump(g_nd_af_lite_counts.w_core_hit);
      else NdAfBump(g_nd_af_lite_counts.w_core_miss);
      rec1_core_memo = true;
    }
    rec2_hashed = true;
  }
  // Lite facts carry the hashes exactly when A-full X (both branches above).
  if (r112_store) NdR112StoreFacts(command, f, (f.family & 4u) != 0, r112_m0);
  const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload) && command.pipeline_state;
  NdAfBankSrc vs, ps;
  const std::vector<NdAfSlotSrc>* list = nullptr;
  if ((f.family & 4u) && command.shader_state && vertex_shader) {
    bump(w.afx);
    vs = NdAfBankOf(command.shader_state->vertex_constants, vertex_shader, kVertexConstantsSize, partial);
    if (pixel_shader)
      ps = NdAfBankOf(command.shader_state->pixel_constants, pixel_shader, kPixelConstantsSize, partial);
    if (!vs || (pixel_shader && !ps)) bump(w.nobank);
    const NativeShader* fps = command.pipeline_state->pixel_shader_resource;
    const uint64_t key = NdMix(NdMix(0xAF5, vertex_shader->hash), fps ? fps->hash : 0);  // not pointers: shaders die
    if (lite && w.lite_list && w.lite_list_key == key) {
      list = w.lite_list;  // The same (VS, PS) pair as the previous A-full X draw
    } else {
      auto [it, inserted] = w.lists.try_emplace(key);
      if (inserted) {
        const uint64_t shared = (vertex_shader->nd_shared_regs[0] | (fps ? fps->nd_shared_regs[0] : 0)) &
                                kNdLshMask;
        it->second = NdAfRecordList(fps ? fps->nd_read_regs : std::array<uint64_t, 4>{}, f.v_ps, shared);
      }
      list = &it->second;
      w.lite_list_key = key;  // (node-based map: the element never moves; lists are never erased)
      w.lite_list = list;
    }
    if (list->size() != f.regs) {
      bump(w.nolist);
      list = nullptr;
    }
  }
  const bool cur_ok = list && vs && (ps || !pixel_shader);
  bool link = false;
  if (cur_ok && w.prev_ok && w.prev_list == list) {
    NdDrawFacts a = w.prev, b = f;  // items 6-8 are the recorder's
    a.isolated = b.isolated = false;
    a.page = b.page = 0;
    a.shared_rest = b.shared_rest = 1;
    link = NdRunLinkFail(a, b, kNdKeyAfullX) == kNdLinkOk;
    if (link) bump(w.links);
  }
  // SDC SR1 step 1 (gta4_quest_sdc bit 1024, count only): this tagged static record's link decision.
  if (command.quest_sdc_item) [[unlikely]] {
    uint32_t code = 1;
    uint64_t vs_groups = 0, ps_groups = 0;
    if (!link) {
      if (!cur_ok) code = 40;
      else if (!w.prev_ok) code = 41;
      else if (w.prev_list != list) code = 42;
      else {
        NdDrawFacts a = w.prev, b = f;
        a.isolated = b.isolated = false;
        a.page = b.page = 0;
        a.shared_rest = b.shared_rest = 1;
        const uint8_t fail = NdRunLinkFail(a, b, kNdKeyAfullX);
        code = 16u + fail;
        if (fail == kNdLinkVs) vs_groups = b.vs_changed & b.vs_read & ~kNdGroupsM[0];
        if (fail == kNdLinkPs) ps_groups = b.ps_changed & b.ps_read & ~b.v_ps;
      }
    }
    QuestSdcItemWorkerLink(command.quest_sdc_item, code, vs_groups, ps_groups);
  }
  // The placement, write, stamp and commit tail, factored into NdAfWorkerCommit (shared with the native G record
  // writer NdAfRecordWrite below) -- the same statements in the same order, the stamp going to this command
  // (window_offset / record_k / eye_serial).
  NdAfCommit commit;
  commit.f = &f;
  commit.vs = &vs;
  commit.ps = &ps;
  commit.list = list;
  commit.link = link;
  commit.cur_ok = cur_ok;
  commit.lite = lite;
  commit.lean = lean;
  commit.serial = serial;
  commit.cpu_level = cpu_level;
  commit.command = &command;
  NdAfWorkerCommit(&commit);
  const NdAfWorkerPlace& p = commit.p;
  // Track C (quest/ndp/ndp.inc NdpAfTap, gta4_quest_c; off: one bool): every placement decision, so the shadow sees
  // heads (p.head: the PREVIOUS draw becomes slot 0 of this draw's window, never stamped here). (S2: after the
  // commit's counters and prev_* updates instead of before them -- NdpAfTap reads neither.)
  if (ndp_af_tap_) [[unlikely]] NdpAfTap(command, p.head);
  rec1_publish((f.family & 4u) != 0, link);
}

// The tail of the real writer, under worker_ring_mutex_ (the caller holds it; nd_window_ring_ mapped): NdAfWorkerStep
// on the writer's cursor, the window write of a placed draw (NdAfWriteWindow: prefix / late head record 0 / record q
// / header), its stamp into the sink -- a command (nd_cmd.window_offset / record_k / eye_serial: every old-path and
// lean draw, behaviour unchanged) or a native draw (NdpDraw::af_window / af_q and kFlagPlaced | kFlagMember, or
// kFlagHead for a chunk start at q 0) -- the lane's real decision report, the window counters, and the writer's
// previous draw = this one (its banks moved in).
void Gta4NativeGraphicsSystem::NdAfWorkerCommit(void* commit) {
  NdAfCommit& c = *static_cast<NdAfCommit*>(commit);
  NdAfWorkerState& w = *nd_af_worker_;
  const bool lite = c.lite;
  const auto bump = [lite](std::atomic<uint64_t>& counter, uint64_t n = 1) {
    if (lite) NdAfBump(counter, n);
    else counter.fetch_add(n, std::memory_order_relaxed);
  };
  const std::vector<NdAfSlotSrc>* const list = c.list;
  // (the body is the std-only nd_af_lite.h NdAfCommitTail -- counters, step, window write, counter deltas, prev_*
  // commit in that order, host-tested against the pre-S2 tail in nd_af_runs_tests 7; only the sink's ring base / timer
  // / stamp / lane report stay here.)
  c.p = NdAfCommitTail<kVertexConstantsSize, kPixelConstantsSize>(
      w, *c.f, *c.vs, *c.ps, list, c.link, c.cur_ok, lite, c.lean, c.serial, bump,
      [&](const NdAfWorkerPlace& p, const auto& write) {
        NdAfCpuWScope place_timer(kAfcWPlace, c.cpu_level);
        const uint64_t base = NdAfRingSegmentBase(worker_ring_segment_ % kNdAfRingSegments);
        uint8_t* window = nd_window_ring_.mapping + base + p.start;
        write(window);  // lite: straight from the banks (nd_af_lite.h; the same bytes as the staging form)
        c.offset = uint32_t(base + p.start);
        if (c.command)
          NdAfStampCmd(static_cast<NativeCommand*>(c.command)->nd_cmd, uint32_t(base + p.start), p.q, c.serial);
        else if (c.draw)
          quest_ndp::NdpStampNative(*c.draw, uint32_t(base + p.start), p.q);
        // quest/lane/lane_writer.inc, gta4_quest_lane bits 1 / 8: this draw's decision and the window it wrote (read
        // back under this lock on check frames only).
        if (lane_w_real_on_) [[unlikely]]
          LaneWorkerRealPlace(c.link, true, p.head, p.open_window, p.start, p.q, p.nwin, uint32_t(base + p.start),
                              window, uint32_t(list->size()));
      },
      [&](const NdAfWorkerPlace&) {
        if (lane_w_real_on_) [[unlikely]]
          LaneWorkerRealPlace(c.link, false, false, false, 0, 0, 0, UINT32_MAX, nullptr, 0);
      });
}

// called from S2 on, quest/ndp/ndp.inc NdpLiveAppend: the REAL writer's write of a native G record -- what
// NdAfWorkerWrite would do for its expansion, from the record-made decision (quest/lane/lane_writer.inc
// LaneRecordDecision on this writer's cursor / list map / previous draw: facts, banks of the record's ring copies,
// list, link, cur_ok, the step it predicted). The first-thing break after an O-CL group, the early returns
// (gta4_quest_nd_runs off / the ring invalid / no window ring: prev_ok cleared, counted in lane_w_resets_; the native
// stays unstamped), the serial reset, `seen` / afx / links counters, the lite list memo, then the shared commit with
// the native as the stamp sink. `step_x`: the commit's step differs from the decision's (never: nothing moves the
// cursor in between -- a tripwire). 1 of 64 writes timed (w_rec_ns) and the af-cpu bucket w_ndp_rec (level >= 1).
void Gta4NativeGraphicsSystem::NdAfRecordWrite(void* record_write) {
  NdAfRecWrite& r = *static_cast<NdAfRecWrite*>(record_write);
  r.committed = false;
  r.written = false;
  r.step_x = false;
  NdAfCpuNoteWorkerThread();
  if (ndp_af_break_ && !ndp_af_mirror_) [[unlikely]] NdpAfLiveBreak();
  if (!REXCVAR_GET(gta4_quest_nd_runs) || !worker_ring_valid_.load(std::memory_order_acquire) || !nd_af_worker_)
      [[unlikely]] {
    if (nd_af_worker_) {
      nd_af_worker_->prev_ok = false;
      ++lane_w_resets_;
    }
    return;
  }
  const uint32_t cpu_level = g_nd_af_cpu_level_w.load(std::memory_order_relaxed);
  NdAfCpuWScope timer(kAfcWNdpRec, cpu_level);
  const uint32_t lean_bits = g_nd_af_lean_w.load(std::memory_order_relaxed);
  const bool lite = (lean_bits & kNdAfLeanWLite) != 0;
  const bool lean = lite || (lean_bits & kNdAfLeanWorker) != 0;
  const auto bump = [lite](std::atomic<uint64_t>& counter, uint64_t n = 1) {
    if (lite) NdAfBump(counter, n);
    else counter.fetch_add(n, std::memory_order_relaxed);
  };
  NdAfCpuWScope lock_timer(kAfcWLock, cpu_level);
  std::lock_guard ring_lock(worker_ring_mutex_);
  lock_timer.Stop();
  if (!nd_window_ring_.mapping) [[unlikely]] {
    nd_af_worker_->prev_ok = false;
    ++lane_w_resets_;
    return;
  }
  NdAfWorkerState& w = *nd_af_worker_;
  const uint32_t serial = worker_ring_serial_;
  if (w.prev_serial != serial) w.prev_ok = false;
  w.prev_serial = serial;
  bump(w.seen);
  if (r.f->family & 4u) {
    bump(w.afx);
    if (!*r.vs || (r.has_ps && !*r.ps)) bump(w.nobank);
    // (the lite memo as the writer moves it: a lookup that did not hit the memo makes this list the memo)
    if (r.list && !(lite && w.lite_list && w.lite_list_key == r.list_key)) {
      w.lite_list_key = r.list_key;
      w.lite_list = r.list;
    }
    if (!r.list) bump(w.nolist);
  }
  if (r.link) bump(w.links);
  NdAfCommit commit;
  commit.f = r.f;
  commit.vs = r.vs;
  commit.ps = r.ps;
  commit.list = r.list;
  commit.link = r.link;
  commit.cur_ok = r.cur_ok;
  commit.lite = lite;
  commit.lean = lean;
  commit.serial = serial;
  commit.cpu_level = cpu_level;
  commit.draw = r.draw;
  r.committed = true;
  NdAfWorkerCommit(&commit);
  r.p = commit.p;
  r.written = commit.p.placed;
  r.step_x = commit.p.placed != r.expect.placed || commit.p.q != r.expect.q || commit.p.start != r.expect.start ||
             commit.p.head != r.expect.head || commit.p.open_window != r.expect.open_window ||
             commit.p.nwin != r.expect.nwin;
}

// RenderWorkerMain, right after QuestLeanExpandRecord made `command` (gta4_quest_lean 2): an
// expansion never passes SnapshotDrawConstants / WriteWorkerRingConstants, so the hook there
// never saw a lean draw -- and only lean draws carry the NdCmd masks a link needs. Same worker
// thread, same command order (records are expanded ahead of their carrier).
void Gta4NativeGraphicsSystem::NdAfWorkerWriteLean(NativeCommand& command) {
  const auto* state = command.pipeline_state.get();
  // lean_pf counts only the draws the hook actually took (seen_pf moved); before, a lean draw
  // while the ring was invalid / the window ring absent was counted in lean_pf but not in
  // seen_pf (lean_pf > seen_pf).
  const uint64_t seen = nd_af_worker_ ? nd_af_worker_->seen.load(std::memory_order_relaxed) : 0;
  NdAfWorkerWrite(command, state ? state->vertex_shader_resource : nullptr,
                  state ? state->pixel_shader_resource : nullptr);
  if (nd_af_worker_ && nd_af_worker_->seen.load(std::memory_order_relaxed) != seen) [[unlikely]]
    nd_af_worker_->lean.fetch_add(1, std::memory_order_relaxed);
}

// -------------------------------------------------------------------------------- recorder --
// NdLatch, after NdAfBlockLatch (af_block: this frame plans runs).
void Gta4NativeGraphicsSystem::NdAfRunsLatch(bool af_block) {
  static_assert(kQuestNdpCarrierCommand == CommandType(63), "NdAfIsBreak's kNdAfNdpCarrier (below)");
  NdAfCpuLatch();  // (nd_af_cpu.inc): level + per-frame thread CPU, every frame
  NdAfCpuScope latch_timer(kAfcLatchEnd);
  // (nd_af_lean.inc): the lean bits of this frame (the worker reads its own copy).
  g_nd_af_lean = REXCVAR_GET(gta4_quest_nd_runs_lean);
  g_nd_af_lean_w.store(g_nd_af_lean, std::memory_order_relaxed);
  g_nd_af_scratch = REXCVAR_GET(gta4_quest_af_scratch) != 0;  // (route profile)
  g_nd_af_facts.Invalidate();  // bit 2: a new frame (current_frame_ is another list)
  NdAfShLatch();  // SH3 (nd_af_shadow.inc): the shadow scope is admitted only by NdAfShFrame (one bool per frame while off)
  NdAfRfLatch();  // REFL (nd_af_refl.inc): the reflection captures are admitted only by NdAfRfFrame
  nd_af_runs_frame_ = false;
  nd_af_replay_ = false;
  // A5 F2 (nd_rec1.inc): decided below for an A-full frame; NdRec1Accept (PrepareFrameTextures, before this)
  // took the frame's facts lines (g_nd_f2.on) and the oracle period (g_nd_f2.chk_n).
  g_nd_f2.frame = g_nd_f2.check = false;
  if (!af_block) [[likely]] {
    // (route profile): entries the last A-full frame left (as the map keeps them) are keyed by
    // another frame's indices: a lookup compares them all, as the map would.
    if (nd_af_runs_ && nd_af_runs_->pred_runs.used) nd_af_runs_->pred_runs.collided = true;
    NdAfMemberLatch(false);  // S10 (nd_af_member.inc): one null test while off
    return;
  }
  if (!nd_af_runs_) nd_af_runs_ = std::make_shared<NdAfRunsState>();
  NdAfRunsState& r = *nd_af_runs_;
  r.window_on = nd_af_window_ready_ && nd_window_ring_.mapping;
  if (!r.logged_ready) {
    r.logged_ready = true;
    NdLog(fmt::format("af-runs ready window={} (runs {}; 2 = live, nd_af_member.inc)",
                      r.window_on ? "on" : "off: launch with gta4_quest_nd_af_layout=1",
                      REXCVAR_GET(gta4_quest_nd_runs)));
  }
  r.facts.clear();
  r.pred_runs.clear();
  r.pred_runs.flat = g_nd_af_scratch;  // (route profile): this frame's store (cleared above)
  r.pred_runs.index_hint = &nd_e9_index_;
  r.pred_runs.frame = &current_frame_;
  r.pred_head = nullptr;
  const uint32_t period = REXCVAR_GET(gta4_quest_nd_runs_or);
  // Lean bit 1 (nd_af_lean.h NdAfOrFrameDecide), live frames only (the shadow's O-R stays the
  // oracle): period 0 = never; every frame.
  r.lean_or = (g_nd_af_lean & kNdAfLeanOr) && REXCVAR_GET(gta4_quest_nd_runs) >= 2;
  r.or_frame = NdAfOrFrameDecide(r.window_on, period, r.or_counter, r.lean_or);
  if (r.or_frame) ++r.or_frames;
  // This frame takes the record-made facts when its records were accepted with facts lines, the facts cache (lean
  // bit 2) and the lite facts (bit 256) are on (the F2 entries are theirs), the window ring is up (the record
  // placement is the window's) and the O-R bytes are wanted only on O-R frames (lean bit 1 with nd_runs >= 2;
  // otherwise every fact wants them and F2 saves nothing). An O-R frame takes F2: its served facts add the bytes
  // from the command (compute below), so O-R checks F2's links byte for byte.
  if (g_nd_f2.latched) [[unlikely]] {
    NdF2Window& fw = g_nd_f2.w;
    ++fw.frames;
    uint32_t off = kNdF2OffCount;
    if (!g_nd_f2.on) off = kNdF2OffView;
    else if ((g_nd_af_lean & (kNdAfLeanFacts | kNdAfLeanRLite)) != (kNdAfLeanFacts | kNdAfLeanRLite)) off = kNdF2OffLean;
    else if (!r.window_on) off = kNdF2OffWindow;
    else if (!r.lean_or) off = kNdF2OffBytes;
    if (off != kNdF2OffCount) {
      ++fw.off[off];
    } else {
      // The oracle's turn counts admitted frames only (no phase lock with the frames F2 skips).
      const uint32_t n = g_nd_f2.chk_n;
      g_nd_f2.frame = true;
      g_nd_f2.check = n && ++g_nd_f2.chk_ctr % n == 0;
      ++fw.f2_frames;
      if (g_nd_f2.check) ++fw.chk_frames;
    }
  }
  nd_af_runs_frame_ = true;
  NdAfMemberLatch(true);  // S10 (nd_af_member.inc): member pipelines, live / replay runs, O-VS
}

namespace {
// Track C C-1 live: the render worker's carrier of native atlas draws
// (Gta4NativeGraphicsSystem::kQuestNdpCarrierCommand, private: static_assert in NdAfRunsLatch) stands for draws the
// A-full writer never saw: the look-ahead stops at it (and the feed's run ends there: graphics_system.cpp's carrier
// block), so no recorder run spans it and every atlas draw keeps its title order.
constexpr CommandType kNdAfNdpCarrier = CommandType(63);
bool NdAfIsBreak(CommandType type) {
  if (type == kNdAfNdpCarrier) [[unlikely]] return true;
  switch (type) {
    case CommandType::kDepthSurfaceHandoff:
    case CommandType::kClear:
    case CommandType::kResolve:
    case CommandType::kTextureLock:
    case CommandType::kTemporalUpdate:
      return true;
    default:
      return false;
  }
}
bool NdAfIsDraw(CommandType type) {
  return type == CommandType::kDrawIndexedPrimitive || type == CommandType::kDrawPrimitive ||
         type == CommandType::kDrawPrimitiveUp;
}
}  // namespace

// The member's NativeSharedConstants bytes as BindCommonDrawState uploads them (false: none).
bool Gta4NativeGraphicsSystem::NdAfRunsShared(const NativeCommand& command,
                                              const NativeRenderingTarget& target,
                                              uint8_t* out) {
  if (!command.pipeline_state || !command.shader_state || !provider_) return false;
  NativeSharedConstantSemanticKey key{};
  bool compact = false;
  if (!BuildSharedConstantKey(command, target, target.width, target.height, target.logical_width,
                              target.logical_height, target.samples,
                              REXCVAR_GET(gta4_quest_compact_shared_key), true, key, compact))
    return false;
  alignas(NativeSharedConstants) unsigned char storage[sizeof(NativeSharedConstants)];
  std::memset(storage, 0, sizeof(storage));
  auto* block = new (storage) NativeSharedConstants{};
  FillNativeSharedConstants(key, command, target.width, target.height, target.logical_width,
                            target.logical_height, target.samples, *block);
  std::memcpy(out, storage, sizeof(storage));
  block->~NativeSharedConstants();
  return true;
}

// NdBeforeDraw (af-runs frames), after NdAfBlockBeforeDraw.
void Gta4NativeGraphicsSystem::NdAfRunsBeforeDraw(const NativeCommand& command,
                                                  const NativeRenderingTarget& target) {
  if (!nd_af_runs_ || !nd_af_block_ || !nd_) return;
  NdAfRunsState& r = *nd_af_runs_;
  const NdAfBlockState& b = *nd_af_block_;
  // c1g-walk merge_lost: an expanded draw after a kSlowG native is recorded singly unless the feed starts a run at it
  // (a view is never a look-ahead head). Off: one bool.
  if (ndp_walk_lost_open_) [[unlikely]]
    NdpWalkNoteCmd(command, b.run_active && b.run.size() == 1 && b.member_command == &command);
  // Only where the title-order feed starts a run.
  if (!b.run_active || b.run.size() != 1 || b.member_command != &command) return;
  const size_t head = nd_e9_index_;
  if (head >= current_frame_.size() || Id(head) != &command) return;
  NdAfCpuScope pred_timer(kAfcPred);  // (nd_af_cpu.inc)
  // RC-0 (quest/ndp/ndp_live.inc): pred_ns[n1, run], 1 of 16 look-aheads under gta4_quest_c_rc PROBE at cpu_buckets >=
  // 1 (0 otherwise: one call, nothing armed)
  const uint64_t ndp_rc_pred_t0 = NdpRcPredBegin();
  const quest_ndp::RcAtExit ndp_rc_pred{[&] {
    if (ndp_rc_pred_t0) [[unlikely]] NdpRcPredEnd(ndp_rc_pred_t0, command);
  }};
  // lean bit 1: the shared BYTES rest (two hashes of a full fill) only where O-R reads it.
  const bool lean_or = r.lean_or;
  const bool want_bytes = !lean_or || r.or_frame;
  // The facts of command i: r.facts, or (lean bit 2) the cache the title-order feed shares
  // (nd_af_lean.inc g_nd_af_facts; the same computation, bytes only when wanted).
  const bool lean_facts = (g_nd_af_lean & kNdAfLeanFacts) != 0;
  // Lean bit 256 (nd_af_lite.inc): memoised run-key hashes; with the facts cache (bit 2) the key's
  // LOD bias bits are kept for the head proof (`lod` = the cache entry's, else null).
  const bool lite = (g_nd_af_lean & kNdAfLeanRLite) != 0;
  // nd_rec1.inc NdF2Fact, gta4_quest_m46 bit 2: on a frame NdAfRunsLatch admitted (the records accepted, lean
  // bits 1 + 2 + 256 with nd_runs >= 2, the window ring) the facts, the placement and the command type come from
  // the records; the R11 command / state prefetch stays (m46 bit 4 drops it). A fact F2 cannot serve takes the
  // code below.
  const bool f2 = g_nd_f2.frame;
  if (f2) g_nd_f2.CtxForget();  // (NdF2Fact's context id: one target in this call)
  const auto compute = [&](size_t i, NdDrawFacts& f, uint64_t* bytes_rest, NdAfFact* lod = nullptr) {
    if (f2 && lod) {
      bool served = false;
      {
        NdAfCpuScope f2_timer(kAfcF2Pred);
        NdF2Result res;
        if (NdF2Fact(i, target, kNdF2SitePred, b.run_cls, res)) {
          NdF2FactsTo(res, f);
          std::copy_n(res.lod.begin(), lod->lod.size(), lod->lod.begin());
          lod->lod_ok = res.lod_ok;
          lod->lod_compact = res.lod_compact;
          served = true;
        }
      }
      if (served) {
        // An O-R frame: the bytes rest the old path takes with the facts, from the command.
        if (bytes_rest && (f.family & 4u)) {
          NdAfCpuScope bytes_timer(kAfcFactsBytes);
          ND_CMD_TOUCH(kNdTouchF2Bytes);
          NdSharedRest(Cmd(i), target, bytes_rest);
        }
        return;
      }
    }
    NdAfCpuScope facts_timer(kAfcPredFacts);
    ND_CMD_TOUCH(kNdTouchPredFacts);  // A5 (nd_rec1.h): NdAfRecorderFacts + NdSharedRest read the command
    f = NdAfRecorderFacts(View(i), lite);
    f.isolated |= target.temporal_shader;
    if (!(f.family & 4u)) return;
    NdAfCpuScope bytes_timer(bytes_rest ? kAfcFactsBytes : kAfcPredRest);  // (F2: pred_rest, level 2)
    f.shared_rest = NdSharedRest(View(i), target, bytes_rest, lite && lod ? lod->lod.data() : nullptr);
    if (lite && lod) {
      lod->lod_ok = f.shared_rest != 0;
      lod->lod_compact = REXCVAR_GET(gta4_quest_compact_shared_key);
    }
  };
  if (lean_facts) {
    g_nd_af_facts.Ensure(current_frame_.size(), NdAfTargetSig(target, true));
  } else {
    // The cached facts depend on the target they were taken with (isolated, NdSharedRest's key and
    // bytes): a head of another target starts the cache over.
    const uint64_t target_sig = NdAfTargetSig(target, false);
    if (r.facts.size() != current_frame_.size() || r.facts_target != target_sig) {
      r.facts.assign(current_frame_.size(), {});
      r.facts_target = target_sig;
    }
  }
  const auto fact = [&](size_t i) -> const NdDrawFacts& {
    if (lean_facts) {
      NdAfFact* x = g_nd_af_facts.Find(i);
      if (x && (x->bytes || !want_bytes)) return x->f;
      if (!x) {
        x = &g_nd_af_facts.Put(i);
        compute(i, x->f, want_bytes ? &x->bytes_rest : nullptr, x);
      } else if (x->f.family & 4u) {  // computed by the feed without the bytes: add them
        NdAfCpuScope bytes_timer(kAfcFactsBytes);
        if (f2) ND_CMD_TOUCH(kNdTouchF2Bytes);  // An O-R frame's bytes, not a facts fallback
        else ND_CMD_TOUCH(kNdTouchPredFacts);
        NdSharedRest(View(i), target, &x->bytes_rest);
      }
      x->bytes = want_bytes;
      return x->f;
    }
    NdAfRunsState::Fact& x = r.facts[i];
    if (x.valid) return x.f;
    x.valid = true;
    compute(i, x.f, want_bytes ? &x.bytes_rest : nullptr);
    return x.f;
  };
  // The shared bytes rest of command i (O-R; its facts were taken by `fact`).
  const auto bytes_rest = [&](size_t i) -> uint64_t {
    fact(i);
    if (lean_facts) {
      const NdAfFact* x = g_nd_af_facts.Find(i);
      return x ? x->bytes_rest : 0;
    }
    return r.facts[i].bytes_rest;
  };
  // Placement of member i in the worker's windows: window ring offset and slot, or none.
  // (A5 F1: the rule is nd_rec1.h NdAfPlacedOf -- stamped, else slot 0 of the window the first draw after it
  // opened by a link -- unchanged; the record check calls the same function.)
  const auto placed = [&](size_t i, uint32_t& window, uint32_t& q) {
    if (f2 && i < g_nd_f2.n) {  // The record's placement (F1: Placed / win / q = NdAfPlacedOf)
      const NdDrawRec1& rec = g_nd_f2.recs1[i];
      const bool on = (rec.bits & kNdRec1Placed) != 0;
      if (g_nd_f2.check) [[unlikely]] {  // the oracle: the rule on the commands now; its answer is used
        uint32_t w0 = 0, q0 = 0;
        const bool old = NdAfPlacedOf(
                             current_frame_.size(), i, [&](size_t k) { return NdRec1StampOf(Cmd(k)); },
                             [&](size_t k) { return NdAfIsDraw(Cmd(k).type); }, w0, q0) != kNdAfPlacedNone;
        ++g_nd_f2.w.place_chk;
        if (old != on || (on && (w0 != rec.win || q0 != rec.q))) ++g_nd_f2.w.place_bad;
        window = w0;
        q = q0;
        return old;
      }
      if (!on) return false;
      window = rec.win;
      q = rec.q;
      return true;
    }
    // plan S2b': on a walk frame the successor scan meets a G carrier as a draw and reads its FIRST native's stamp (the
    // native's ring serial is its eye serial): an unstamped opener whose window the first native opened by a link is
    // slot 0 of it. Type 63 is no draw (NdAfIsDraw), so without this the scan would skip the carrier and read a later
    // command's stamp. Off (no walk frame): the old lambdas.
    if (ndp_walk_frame_) [[unlikely]]
      return NdAfPlacedOf(
                 current_frame_.size(), i,
                 [&](size_t k) {
                   const NativeCommand& x = CmdC(k);
                   if (x.type == kNdAfNdpCarrier && NdpWalkCarrier(x)) {
                     uint32_t w = UINT32_MAX, nq = 0, vs_off = 0, serial = 0;
                     NdpWalkFirstStamp(x, w, nq, vs_off, serial);
                     return NdRec1StampOfNative(w, nq, vs_off, serial);
                   }
                   return NdRec1StampOf(x);
                 },
                 [&](size_t k) {
                   const NativeCommand& x = CmdC(k);
                   return NdAfIsDraw(x.type) || (x.type == kNdAfNdpCarrier && NdpWalkCarrier(x));
                 },
                 window, q) != kNdAfPlacedNone;
    return NdAfPlacedOf(
               current_frame_.size(), i,
               [&](size_t k) {
                 ND_CMD_TOUCH(kNdTouchPredPlace);  // The stamp fields
                 return NdRec1StampOf(View(k));
               },
               [&](size_t k) {
                 ND_CMD_TOUCH(kNdTouchPredPlace);  // The successor scan's type reads
                 return NdAfIsDraw(Lite(k).type);
               },
               window, q) != kNdAfPlacedNone;
  };
  ++r.heads;
  NdDrawFacts last = fact(head);
  uint32_t n = 1, last_window = 0, last_q = 0;
  bool windows = r.window_on && placed(head, last_window, last_q);
  // gta4_quest_af_scratch 1 fills the state's lists (capacity kept across heads and frames; nothing
  // below re-enters this function), 0 fresh ones per head.
  std::vector<size_t> members_own;
  std::vector<std::pair<uint32_t, uint32_t>> slots_own;
  std::vector<size_t>& members = g_nd_af_scratch ? r.la_members : members_own;
  std::vector<std::pair<uint32_t, uint32_t>>& slots = g_nd_af_scratch ? r.la_slots : slots_own;
  members.clear();
  members.push_back(head);
  slots.clear();
  slots.emplace_back(last_window, last_q);
  // The native items (only ever filled on a walk frame; empty: a command-only run)
  std::vector<NdAfPredNative>& nat = r.la_nat;
  nat.clear();
  uint8_t stop = kNdAfStopEnd, link_why = 0;
  // Without a window for the head the live path draws it alone.
  if (r.window_on && !windows) stop = kNdAfStopWindow;
  // NdClassifyDraw keeps the frame's G-buffer state in title order (a light / ps41 draw closes
  // the G-buffer, a new target opens a set): the look-ahead must not move it ahead of the draws
  // between the head and the draw it stops at (the feed, the census, the stats and the O-G span
  // would see those draws as "closed").
  struct GbufState {
    NdState& s;
    const decltype(NdState::gbuf_sets) sets;
    const uint32_t count;
    const bool closed;
    ~GbufState() {
      s.gbuf_sets = sets;
      s.gbuf_set_count = count;
      s.gbuf_closed = closed;
    }
  };
  const GbufState gbuf_restore{*nd_, nd_->gbuf_sets, nd_->gbuf_set_count, nd_->gbuf_closed};
  // SH3 (nd_af_shadow.inc NdAfRunClass): the head's class (the feed's run started at it); a member
  // must be of the same class (G-buffer by NdClassifyDraw as before, or a shadow-atlas occluder).
  const uint8_t head_cls = b.run_cls;
  const bool r112_prefetch = (g_r112 & quest_r112::kPrefetch) != 0;
  for (size_t j = head + 1; stop != kNdAfStopWindow && j < current_frame_.size(); ++j) {
    if (r112_prefetch && !f2) {  // the look-ahead's own first touches, ahead of it (prefetch only)
      ND_CMD_TOUCH_N(kNdTouchPredPrefetch, 3);
      if (j + 4 < current_frame_.size()) R112PrefetchCommand(current_frame_[j + 4]);
      if (j + 2 < current_frame_.size()) R112PrefetchState(current_frame_[j + 2]);
      if (j + 1 < current_frame_.size()) R112PrefetchObjects(current_frame_[j + 1]);
    } else if (r112_prefetch && !g_nd_f2.no_pf) {
      // NdAfRunClass and the recorder-time read still touch the command and its state; the facts' objects (the
      // shaders' read masks, the index buffer) are not read. m46 bit 4 drops this (A/B).
      ND_CMD_TOUCH_N(kNdTouchPredPrefetch, 2);
      if (j + 4 < current_frame_.size()) R112PrefetchCommand(current_frame_[j + 4]);
      if (j + 2 < current_frame_.size()) R112PrefetchState(current_frame_[j + 2]);
    }
    const NativeCommand& c = current_frame_[j];
    bool is_draw, is_break;
    if (f2 && j < g_nd_f2.n) {  // The type from the record (Valid = NdAfIsDraw, Brk = NdAfIsBreak)
      const uint32_t bits = g_nd_f2.recs1[j].bits;
      is_draw = (bits & kNdRec1Valid) != 0;
      is_break = (bits & kNdRec1Brk) != 0;
      if (g_nd_f2.check) [[unlikely]] {  // the oracle: the command's type; its answer is used
        const bool draw_now = NdAfIsDraw(c.type), break_now = !draw_now && NdAfIsBreak(c.type);
        ++g_nd_f2.w.type_chk;
        if (is_draw != draw_now || is_break != break_now) ++g_nd_f2.w.type_bad;
        is_draw = draw_now;
        is_break = break_now;
      }
    } else {
      ND_CMD_TOUCH(kNdTouchPredClass);  // The type
      is_draw = NdAfIsDraw(c.type);
      is_break = !is_draw && NdAfIsBreak(c.type);
    }
    if (!is_draw) {
      if (is_break) {
        // S2a/b: on a walk frame a G carrier is no break: the look-ahead continues into its natives -- their class
        // and link items 1-5 from the worker's record-made facts (the frame's facts side array), items 6-8 (isolated
        // / page / shared_rest) deferred to the proof on the view (the native carries the previous member's values
        // here, so the next member is judged against them; the proof requires the view's own to equal them,
        // NdAfHeadProveNative, fb[link68]), the window continuity from the native stamps -- then past the carrier
        // into the commands after it. A native without facts / stamp stops the run (its natives from there are kSlowG
        // singles, counted on the c1g-walk line).
        if (ndp_walk_frame_ && c.type == kNdAfNdpCarrier && NdpWalkCarrier(c)) [[unlikely]] {
          // (an O-CL-G walk sample's span edge stops the walk at a carrier too -- GWalkSpanStop)
          if (ndp_oclg_walk_ && NdpWalkStopsBefore(head, j) == 1) {
            stop = kNdAfStopCmd;
            break;
          }
          bool ok = head_cls == kNdAfRunGbuf && r.window_on && windows;
          if (!ok) stop = head_cls == kNdAfRunGbuf ? kNdAfStopWindow : kNdAfStopClass;
          for (uint32_t sub = 0; ok && sub < c.quest_ndp_count; ++sub) {
            uint32_t window = 0, q = 0;
            const NdDrawFacts* const xf = static_cast<const NdDrawFacts*>(NdpWalkNativeAt(c, sub, window, q));
            if (!xf) {
              stop = kNdAfStopWindow;
              ok = false;
              break;
            }
            NdDrawFacts x = *xf;
            x.isolated = false;  // (a view is never temporal; the proof checks the flags)
            x.page = last.page;
            x.shared_rest = last.shared_rest;
            x.shared_bytes_rest = last.shared_bytes_rest;
            if (const uint8_t fail = NdRunLinkFail(last, x, kNdKeyAfullX); fail != kNdLinkOk) {
              stop = kNdAfStopLink;
              link_why = fail;
              ok = false;
              break;
            }
            if (!((window == last_window && q == last_q + 1) || (window != last_window && q == 0))) {
              stop = kNdAfStopWindow;
              ok = false;
              break;
            }
            last_window = window;
            last_q = q;
            slots.emplace_back(window, q);
            members.push_back(j);
            nat.resize(members.size());
            nat.back() = NdAfPredNative{sub, last.page, last.shared_rest};
            last = x;
            ++n;
          }
          if (ok) continue;
          break;
        }
        stop = kNdAfStopCmd;
        break;
      }
      ++r.cmd_other;
      continue;
    }
    // the sample stop: never a member before a sampled G opener's carrier (the O-CL-G replay must hold the opener),
    // never a mirrored expansion (the production arm skips them). Counted stop[opener-member] on the c1g-walk line.
    // (on an O-CL-G walk-sample frame also the span stop, and a production-arm mirrored expansion is passed over --
    // transparent, no member: the record loop skips it before any hook)
    if (ndp_walk_frame_) [[unlikely]] {
      const uint8_t act = NdpWalkStopsBefore(head, j);
      if (act == 2) continue;
      if (act == 1) {
        stop = kNdAfStopCmd;
        break;
      }
    }
    ND_CMD_TOUCH(kNdTouchPredClass);  // NdAfRunClass
    if (NdAfRunClass(c, target) != head_cls) {
      stop = kNdAfStopClass;
      break;
    }
    const NdDrawFacts& x = fact(j);
    if (const uint8_t fail = NdRunLinkFail(last, x, kNdKeyAfullX); fail != kNdLinkOk) {
      stop = kNdAfStopLink;
      link_why = fail;
      break;
    }
    if (r.window_on) {
      uint32_t window = 0, q = 0;
      if (!windows || !placed(j, window, q) ||
          !((window == last_window && q == last_q + 1) || (window != last_window && q == 0))) {
        stop = kNdAfStopWindow;
        break;
      }
      last_window = window;
      last_q = q;
      slots.emplace_back(window, q);
    }
    members.push_back(j);
    if (!nat.empty()) [[unlikely]] nat.resize(members.size());  // (S2: a command item after a native)
    last = x;
    ++n;
  }
  r.pred_head = &command;
  r.pred_n = n;
  r.pred_stop = stop;
  r.pred_link = link_why;
  r.members += n;
  // nd_rec1.inc: on a record-check frame, the shared key's command-part ids of this run (one target) are
  // checked by meaning (equal ids => equal observe-mode keys).
  if (nd_rec1_check_frame_) [[unlikely]] NdRec1CheckRunShared(members, target);
  // (SH3 fix) af-sh stop= / pred=: where the look-ahead stops at a shadow head.
  if (head_cls == kNdAfRunShadow) [[unlikely]] {
    NdAfShNoteDiag(kNdShDiagStop, stop == kNdAfStopLink ? uint8_t(kNdAfStopCount + link_why) : stop);
    if (r.window_on && n >= 2) NdAfShNoteDiag(kNdShDiagPred, 0);
  }
  if (head_cls == kNdAfRunRefl) [[unlikely]] {  // REFL: the same af-refl stop= / pred=
    NdAfRfNoteDiag(kNdShDiagStop, stop == kNdAfStopLink ? uint8_t(kNdAfStopCount + link_why) : stop);
    if (r.window_on && n >= 2) NdAfRfNoteDiag(kNdShDiagPred, 0);
  }
  if (!r.window_on || n < 2) return;
  {
    // S10: the prediction for the live path / the O-G alt 3 replay (nd_af_member.inc).
    NdAfRunsState::PredRun& p = r.pred_runs.At(&command, head);  // The map's operator[]
    p.members.clear();
    for (const size_t i : members) p.members.push_back(&current_frame_[i]);
    p.slots = slots;
    p.shadow = head_cls == kNdAfRunShadow;
    p.refl = head_cls == kNdAfRunRefl;
    // The native items (a G walk frame only; else empty, as before)
    if (!nat.empty()) [[unlikely]] {
      p.nat = nat;
      NdpWalkNotePred(uint32_t(std::count_if(nat.begin(), nat.end(),
                                             [](const NdAfPredNative& x) { return x.sub != UINT32_MAX; })));
    } else if (!p.nat.empty()) {
      p.nat.clear();
    }
  }

  // Lean bit 1: the slots below are read before NdAfLiveAccept rewrites them only by O-R.
  if (lean_or && !r.or_frame) return;
  // Shared slots (the recorder's part of the record) and O-R bytes.
  const NativeCommand& h = View(head);
  const NativeShader* vs = h.pipeline_state ? h.pipeline_state->vertex_shader_resource : nullptr;
  const NativeShader* ps = h.pipeline_state ? h.pipeline_state->pixel_shader_resource : nullptr;
  if (!vs || !nd_af_worker_view_.load(std::memory_order_acquire)) return;
  std::vector<NdAfSlotSrc> list;
  {
    const uint64_t shared = (vs->nd_shared_regs[0] | (ps ? ps->nd_shared_regs[0] : 0)) & kNdLshMask;
    list = NdAfRecordList(ps ? ps->nd_read_regs : std::array<uint64_t, 4>{}, last.v_ps, shared);
  }
  const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload);
  uint8_t head_ps[kPixelConstantsSize] = {};
  uint32_t head_ps_bytes = 0;
  uint64_t head_rest = bytes_rest(head);
  NdAfOrCounts c{};
  for (size_t m = 0; m < members.size(); ++m) {
    if (!nat.empty() && nat[m].sub != UINT32_MAX) [[unlikely]] continue;  // (S2: a native has no command here)
    const NativeCommand& cmd = View(members[m]);
    // The record must lie inside its window and the window inside the ring: R here is the
    // head's list, the window's R the worker's (equal for one family; a mismatch must never
    // write past the 64 KiB window or the ring's end).
    if (uint64_t(slots[m].first) + kNdAfRingWindowBytes > nd_window_ring_.capacity ||
        kNdAfWinRecords + (uint64_t(slots[m].second) + 1) * list.size() * 16 > kNdAfRingWindowBytes) {
      ++r.nomat;
      continue;
    }
    uint8_t* window = nd_window_ring_.mapping + slots[m].first;
    std::array<uint8_t, sizeof(NativeSharedConstants)> sh{};
    bool have_sh = false;
    {
      NdAfCpuScope lsh_timer(kAfcPredLsh);
      ND_CMD_TOUCH(kNdTouchPredLsh);
      have_sh = NdAfRunsShared(cmd, target, sh.data());
      if (have_sh) NdAfWriteSlots(window, slots[m].second, list, 2, sh.data(), uint32_t(sh.size()));
    }
    if (!r.or_frame) continue;
    NdAfCpuScope or_timer(kAfcPredOr);
    // Lean draws' banks are their host ring copies (NdAfBankOf), not materialized bytes.
    const NdAfBankSrc vm = cmd.shader_state ? NdAfBankOf(cmd.shader_state->vertex_constants, vs,
                                                         kVertexConstantsSize, partial)
                                            : NdAfBankSrc{};
    const NdAfBankSrc pm = cmd.shader_state && ps ? NdAfBankOf(cmd.shader_state->pixel_constants, ps,
                                                               kPixelConstantsSize, partial)
                                                  : NdAfBankSrc{};
    if (!vm || (ps && !pm) || !have_sh) {
      ++r.nomat;
      continue;
    }
    const uint32_t vb = vm.bytes, pb = pm.bytes;
    uint8_t host_vs[kVertexConstantsSize] = {}, host_ps[kPixelConstantsSize] = {};
    NdAfBankCopyHost(vm, host_vs, kVertexConstantsSize);
    NdAfBankCopyHost(pm, host_ps, kPixelConstantsSize);
    if (m == 0) {
      std::memcpy(head_ps, host_ps, sizeof(head_ps));
      head_ps_bytes = pb;
      // src: the old path's worker-ring copy of the head's c0..c11 equals the materialized bytes.
      // For a lean source that copy IS the source (memcmp of a buffer with itself: the check was
      // blind); instead the window's source must be the very copy the draw binds
      // (worker_vertex_constants_offset) and still hash to what the producer wrote (XXH3 at the
      // copy, only with gta4_native_worker_constant_ring_validate latched; else hash 0, unchecked).
      if (vm.host) {
        const ConstantStateVersion& v = *cmd.shader_state->vertex_constants;
        if (!worker_constant_ring_.mapping || !cmd.worker_vertex_constants_offset ||
            vm.host != worker_constant_ring_.mapping + cmd.worker_vertex_constants_offset ||
            (v.quest_lean_host_hash &&
             XXH3_64bits(v.quest_lean_host, v.quest_lean_host_bytes) != v.quest_lean_host_hash))
          ++r.src;
      } else if (worker_constant_ring_.mapping && cmd.worker_vertex_constants_offset &&
                 std::memcmp(worker_constant_ring_.mapping + cmd.worker_vertex_constants_offset,
                             host_vs, std::min<uint32_t>(vb, 192)) != 0) {
        ++r.src;
      }
    }
    NdAfOrBanks banks{host_vs, vb, host_ps, pb, sh.data(), uint32_t(sh.size())};
    const NdAfOrCounts before = c;
    NdAfOrMember(window, slots[m].second, list, banks, head_ps, head_ps_bytes, vs->nd_read_regs,
                 ps ? ps->nd_read_regs : std::array<uint64_t, 4>{}, c);
    if (bytes_rest(members[m]) != head_rest) ++c.sh_rest;
    if (c.Diffs() != before.Diffs() && r.diff_logs < 16) {
      ++r.diff_logs;
      NdLog(fmt::format("af-runs or-diff f={} head={} member={} q={} window=+{} R={} hdr={} vs={} "
                        "ps={} sh={} prefix={} ps_rest={} sh_rest={}",
                        diagnostic_submitted_frame_, head, members[m], slots[m].second,
                        slots[m].first, list.size(), c.hdr - before.hdr, c.rec_vs - before.rec_vs,
                        c.rec_ps - before.rec_ps, c.rec_sh - before.rec_sh,
                        c.prefix - before.prefix, c.ps_rest - before.ps_rest,
                        c.sh_rest - before.sh_rest));
    }
  }
  r.orc.Add(c);
}

// nd_af_block.inc NdAfBlockFlush: the feed's run that started at `head` ended with `members`
// members (before its n >= 2 test); `why` = kNdAfEnd*.
void Gta4NativeGraphicsSystem::NdAfRunsObserved(const NativeCommand* head, uint32_t members,
                                                uint8_t why) {
  if (!nd_af_runs_frame_ || !nd_af_runs_) return;
  NdAfRunsState& r = *nd_af_runs_;
  // (a run the live path issued at its head -- kNdAfEndHead -- is not a decision either.)
  if (!head || head != r.pred_head || !members || why == kNdAfEndOracle || why == kNdAfEndHead) {
    if (head == r.pred_head) ++r.cmp_skip;
    r.pred_head = nullptr;
    return;
  }
  const NdAfRunCmp cmp = NdAfCompareRun(r.pred_n, members);
  ++r.cmp[cmp];
  if (cmp == kNdAfCmpLong) ++r.long_why[std::min<uint32_t>(why, 15)];
  if (cmp == kNdAfCmpShort) {
    ++r.short_why[r.pred_stop];
    if (r.pred_stop == kNdAfStopLink) ++r.short_link[r.pred_link];
  }
  r.pred_head = nullptr;
}

// NdEndFrame, after NdAfBlockEndFrame (its last run is observed).
void Gta4NativeGraphicsSystem::NdAfRunsEndFrame() {
  NdAfCpuEndFrame(g_nd_af_lean, REXCVAR_GET(gta4_quest_nd_runs));  // (nd_af_cpu.inc): af-cpu line
  NdAfCpuScope end_timer(kAfcLatchEnd);
  nd_af_replay_ = false;
  NdAfShEndFrame();      // SH3 (nd_af_shadow.inc): af-sh line, O-SH frame end
  NdAfRfEndFrame();      // REFL (nd_af_refl.inc): af-refl line, O-RF frame end
  NdAfMemberEndFrame();  // S10 (nd_af_member.inc)
  if (!nd_af_runs_frame_ || !nd_af_runs_) return;
  nd_af_runs_frame_ = false;
  NdAfRunsState& r = *nd_af_runs_;
  r.facts.clear();
  r.pred_runs.clear();
  if (++r.frames % kNdAfRunsLogFrames) return;
  const double frames = kNdAfRunsLogFrames;
  uint64_t w[11] = {};
  const bool worker_seen = nd_af_worker_view_.load(std::memory_order_acquire) != nullptr;
  if (const NdAfWorkerState* worker = nd_af_worker_view_.load(std::memory_order_acquire)) {
    const NdAfWorkerState& k = *worker;
    w[0] = k.windows.load(std::memory_order_relaxed);
    w[1] = k.records.load(std::memory_order_relaxed);
    w[2] = k.chunks.load(std::memory_order_relaxed);
    w[3] = k.full.load(std::memory_order_relaxed);
    w[4] = k.closes.load(std::memory_order_relaxed);
    w[5] = k.nolist.load(std::memory_order_relaxed);
    w[6] = k.seen.load(std::memory_order_relaxed);
    w[7] = k.lean.load(std::memory_order_relaxed);
    w[8] = k.afx.load(std::memory_order_relaxed);
    w[9] = k.nobank.load(std::memory_order_relaxed);
    w[10] = k.links.load(std::memory_order_relaxed);
  }
  std::string long_why, short_why;
  for (uint32_t i = 0; i < r.long_why.size(); ++i)
    if (r.long_why[i])
      long_why += fmt::format("{}{}:{}", long_why.empty() ? "" : ",", NdAfEndName(uint8_t(i)), r.long_why[i]);
  for (uint32_t i = 0; i < kNdAfStopCount; ++i) {
    if (!r.short_why[i]) continue;
    short_why += fmt::format("{}{}:{}", short_why.empty() ? "" : ",", kNdAfStopNames[i], r.short_why[i]);
    if (i == kNdAfStopLink)
      for (uint32_t k = 1; k < kNdLinkCount; ++k)
        if (r.short_link[k]) short_why += fmt::format("/{}:{}", kNdLinkFailNames[k], r.short_link[k]);
  }
  const NdAfOrCounts& c = r.orc;
  NdLog(fmt::format(
      "af-runs frames={} heads_pf={:.1f} members_pf={:.1f} pred: eq={} long={} short={} cmp_skip={} "
      "long_why={} short_why={} | worker: windows_pf={:.1f} records_pf={:.1f} chunks={} full={} "
      "closes={} nolist={} seen_pf={:.1f} lean_pf={:.1f} afx_pf={:.1f} nobank={} links_pf={:.1f} "
      "state={} | or: frames={} members={} regs={} diffs={} hdr={} vs={} ps={} sh={} "
      "prefix={} ps_rest={} sh_rest={} src={} nomat={} | og: replay_draws={} | cmd_other={} "
      "window={}",
      r.frames, double(r.heads) / frames, double(r.members) / frames, r.cmp[kNdAfCmpEqual],
      r.cmp[kNdAfCmpLong], r.cmp[kNdAfCmpShort], r.cmp_skip, long_why.empty() ? "-" : long_why,
      short_why.empty() ? "-" : short_why, double(w[0] - r.w_windows) / frames,
      double(w[1] - r.w_records) / frames, w[2] - r.w_chunks, w[3] - r.w_full, w[4] - r.w_closes,
      w[5] - r.w_nolist, double(w[6] - r.w_seen) / frames, double(w[7] - r.w_lean) / frames,
      double(w[8] - r.w_afx) / frames, w[9] - r.w_nobank, double(w[10] - r.w_links) / frames,
      worker_seen ? "on" : "none", r.or_frames, c.members, c.regs, c.Diffs() + r.src, c.hdr,
      c.rec_vs, c.rec_ps, c.rec_sh, c.prefix, c.ps_rest, c.sh_rest, r.src, r.nomat, r.replay,
      r.cmd_other, r.window_on ? "on" : "off"));
  r.w_windows = w[0];
  r.w_records = w[1];
  r.w_chunks = w[2];
  r.w_full = w[3];
  r.w_closes = w[4];
  r.w_nolist = w[5];
  r.w_seen = w[6];
  r.w_lean = w[7];
  r.w_afx = w[8];
  r.w_nobank = w[9];
  r.w_links = w[10];
  r.heads = r.members = r.cmp_skip = r.or_frames = r.nomat = r.src = r.cmd_other = r.replay = 0;
  std::fill(std::begin(r.cmp), std::end(r.cmp), 0);
  r.long_why = {};
  r.short_why = {};
  r.short_link = {};
  r.orc = {};
}

void Gta4NativeGraphicsSystem::NdAfRunsDestroy() {
  nd_af_runs_frame_ = false;
  nd_af_replay_ = false;
  NdAfMemberDestroy();  // S10 (nd_af_member.inc)
  nd_af_runs_.reset();
  // nd_af_worker_ stays: the worker thread may be inside NdAfWorkerWrite; it holds no device
  // object (the window ring belongs to nd_af_window.inc and is checked by nd_af_window_ready_).
}

// ------------------------------------------------------------------------------ O-G alt 2 --
bool Gta4NativeGraphicsSystem::NdAfRunsOgBegin(const char** why) {
  if (!nd_af_block_frame_ || !nd_af_block_ || !nd_af_runs_) {
    *why = "afull-needs-nd_runs";
    return false;
  }
  NdAfBlockEndRun(kNdAfEndOracle);  // the run open at V: planned now (its members get blocks)
  if (nd_af_block_->placed.empty()) {
    *why = "afull-no-block-members";
    return false;
  }
  nd_af_replay_draws_ = 0;
  nd_af_replay_ = true;
  return true;
}

void Gta4NativeGraphicsSystem::NdAfRunsOgEnd() {
  nd_af_replay_ = false;
  if (nd_af_runs_) nd_af_runs_->replay += nd_af_replay_draws_;
}

// RecordIndexedPrimitive (nd_af_replay_: an O-G alt 2 replay), in place of the old path's draw.
bool Gta4NativeGraphicsSystem::NdAfRunsReplayDraw(VkCommandBuffer command_buffer,
                                                  const NativeCommand& command, uint32_t drawn_count) {
  if (!nd_af_block_) return false;
  // The old path draws nothing under these attribution modes (RecordIndexedPrimitive): neither
  // does the replay, or B would hold a draw A does not.
  if (const uint32_t attribution = REXCVAR_GET(gta4_native_debug_gpu_attribution);
      attribution && attribution != 1)
    return false;
  NdAfBlockState& s = *nd_af_block_;
  const auto found = s.placed.find(&command);
  if (found == s.placed.end()) return false;
  const auto block = s.cache.blocks.find(found->second.block);
  if (block == s.cache.blocks.end()) return false;
  NdAfBlock& b = block->second;
  const uint32_t j = found->second.j;
  if (j >= b.icount.size() || drawn_count != b.icount[j]) return false;
  const auto alloc = s.allocs.find(b.alloc);
  if (alloc == s.allocs.end()) return false;
  const auto page = s.pages.find(alloc->second.page);
  if (page == s.pages.end()) return false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkDeviceSize base = alloc->second.offset;
  BindNativeVertexBuffer(command_buffer, found->second.stream, page->second.buffer, base + b.layout.vb_offset);
  dfn.vkCmdBindIndexBuffer(command_buffer, page->second.buffer, base + b.layout.ib_offset,
                           b.layout.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
  dfn.vkCmdDrawIndexed(command_buffer, b.icount[j], 1, b.ibase[j], 0, 0);
  b.gpu_last_use = std::max(b.gpu_last_use, s.cache.stamp);
  ++nd_af_replay_draws_;
  return true;
}
