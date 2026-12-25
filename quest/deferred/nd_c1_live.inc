// C1 steps Sh2-Sh4: the renderer's part of the title-side cull of the shadowzdir_vs0 occluders outside the sun-shadow
// atlas clip volume. Included by graphics_system.cpp inside rex::graphics::gta4_native after quest/m28/m28_thold.inc
// (it reads g_qws_distrust of quest/cpu/watch_s4.inc). The std-only part (key, table, seqlock, watch test, decision) is
// quest/deferred/nd_c1_live.h; the title's part is in gta4-recomp gta4_native_hooks.cpp (QuestC1Draw /
// QuestC1OnPresent).
//
// gta4_quest_cull_sh (nd_sh_probe.inc): 0 off (default), 1 the P-C1 / P-C1b census (Sh1), 2 MARKS, 3 CULL.
//   2: the title tests every vs0 occluder of the atlas against the bounds table and sends the ones proved outside
//      with kDrawCommandOriginC1Marked; nothing is dropped (picture identical by construction).
//   3: the title does not capture them (the DrawIndexedPrimitive hook returns before ConsumeNativeDrawDirtyState: the
//      dirty bits stay for the next captured command; QuestRadarStatsDraw and temporal_host::Draw still run first).
//      With gta4_quest_cull_sh_check 1 every gta4_quest_cull_sh_check_n-th would-be drop is sent marked instead, so
//      the worker's checks below run in the cull arm too.
// The pieces here:
//   * the shared block (nd_c1_live.h C1Shared): allocated on the title's first query (ExecuteTitleCommand
//     kQuestShadowDecision op kC1OpShared, C1ExecuteQuery), never freed (the title keeps the pointer);
//   * C1ProducerPresent (every captured Present, title thread, command_capture_mutex_): the watch trust (active, not
//     validate, no S4 distrust, every physical alias watched -- rex::memory::PhysicalWatchAllAliases, epochs allocated)
//     and the epoch arrays; a 0 -> 1 trust transition bumps the table epoch (slots filled while the watch was not
//     trusted never serve a cut). C1OnShutdown: Shutdown un-trusts, unpublishes the arrays and bumps the epoch; the
//     destructor leaks the arrays once published (the title may hold the pointers until its next latch);
//   * the S2-A stagger handshake (nd_sh_held.inc ShHeldLatch): C1StaggerBlocked refuses a stagger while the title may
//     drop (kShRefuseC1), C1NoteStagger publishes a stagger build frame (the title's veto);
//   * the worker (retain_assembled, every retained draw while value >= 2): publishes the atlas (the depth surface of the
//     first NdShtShadowTargets draw: handle, width, height); fills the slot of a draw sent with
//     kDrawCommandOriginC1Req (its own key from the command, C1Scan of the captured payload within
//     gta4_quest_cull_sh_fill indices per worker frame, the VB / IB watch proofs; a negative slot when unwatched,
//     over the whole budget or the scan is not usable, retried after 300 title frames; the watch proofs read only when
//     their physical address is the resource's own: proof_race = no fill now); and with check 1 tests every marked draw
//     again with ITS data: bad (the bindings: VS hash vs0, no PS, depth = the atlas, no RT0), bad_geom (its own key ->
//     C1Scan of its payload -> its bank -> nd_c1_clip.h: not outside), key_miss (its key has no slot in the title's
//     epoch, origin bits 8..15: the title's key differed; key_epoch = the epoch moved on, not looked up; key_miss_evict
//     = the chain lost a slot to eviction in the last 4 title frames, not counted), gen_drift (a VB / IB generation
//     changed since the fill: diagnostic only). Negative-control marks (kC1OriginNeg) count in neg_bad / neg_bad_geom /
//     neg_key_miss instead (gates: 0 for the plain counters, > 0 for the neg ones). neg 5:
//     the fills use the key one vertex later (C1NegKeyShift), as the title's lookups;
//   * O-C1 (gta4_quest_sh_oracle_alt 3, nd_af_shadow.inc): on a sample frame path A records every marked atlas draw
//     with all its bindings but without vkCmdDraw* (the debug index cap below one primitive, no merge across it),
//     path B records every entry; T_A == T_B bit for bit = the marked draws write no pixel (NdC1OshBeforeDraw,
//     NdC1OshMarked).
// Cost at 0: the worker reads one cvar per Present (C1WorkerPresent); retain_assembled tests c1_worker_on_; the
// producer's Present one pointer load; the recorder's merge loop and draw one bool (nd_c1_osh_frame_).
//
// Logcat GTA4ND, every 300 worker frames while value >= 2:
//   c1 frames=<title frames> mode= check= neg= cand=<vs0 atlas draws/f> hit=<% of looked-up> miss=<n/f> stale=<n/f>
//     marked=<n/f> keep=[atlas:..,vs:..,prim:..,bounds:..,dirty_buf:..,decl:..,pos_stream:..,trust:..,a0:..,
//     nonfinite:..,inside:..] fill_idx=<indices/worker frame> fill_us=<us/worker frame> evict=<n> | dropped=<n/f>
//     check_pass=<n> req=<n/f> negslot=<n> torn=<n> notrust_f=<n> | wk frames= wk_req= fills= fresh= defer=
//     neg=[unwatched:..,budget:..,scan:..] key_refused= untrusted= | check wk_marked= checked= bad= bad_geom= gen_drift=
//     key_miss= geom_skipped= nobank= neg_marked= lost_dirty=<n> (of <consumes checked>) key_epoch= key_miss_evict=
//     proof_race= | neg_inner= neg_cross= neg_fake= neg_key= neg_unsync= neg_stale= neg_bad= neg_bad_geom=
//     neg_key_miss= | veto_f= memo=
//   and with gta4_quest_cull_sh_lite != 0 (W, below C1WorkerNote; 7.17): ... | lite=<1|2> w_ns=<ns per candidate,
//     sampled 1/16> w_timed= w_fill=<fills asked> w_defer= w_race= carry=<masks widened> carry_cut=<masks taken> w_checked=
//     w_overlap=<W marks withheld: the title's own C1 bits on the draw> | cmp agree= more= more_hard= unseen= div=
//     div_hard= div_why=[W keep reasons] more_why=[title keep classes] wc=[cand:..,hit:..,miss:..,stale:..,negslot:..,
//     fill:..,memo:..] (value 2 only: W's own counters; value 1: the cand..memo fields above are the worker's own
//     decisions, the title adds nothing).

// (deferred/nd_c1_live.h is included by graphics_system.cpp at global scope, before the namespace: it includes <atomic>.)

REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_check, 0, "GTA IV/Graphics/Native Renderer",
                      "C1 (gta4_quest_cull_sh 2 / 3): 1 = the worker tests every marked draw again with its own "
                      "data (bad / bad_geom / key_miss / gen_drift), the title counts lost dirty bits (lost_dirty), and "
                      "with 3 every gta4_quest_cull_sh_check_n-th would-be drop is sent marked instead")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_check_n, 16, "GTA IV/Graphics/Native Renderer",
                      "C1: with gta4_quest_cull_sh 3 and _check 1, one in N would-be drops is sent marked")
    .range(1, 1024)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_check_idx, 0, "GTA IV/Graphics/Native Renderer",
                      "C1: indices per worker frame the geometry re-test (check 1) may scan (0 = every marked draw)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "C1 NEGATIVE CONTROLS (marks are never dropped): 1 = also mark the first inside vs0 draw of "
                      "every a0 value (>= 300 indices) per frame, 2 = also mark the draws outside only with the inward "
                      "epsilon -5 % max|Wc|, 3 = (value 3) clear the device VS-constant dirty word at every drop "
                      "(constants corrupted on purpose: lost_dirty > 0), 4 = also mark the draws whose box replaced by "
                      "a point beyond +x tests outside (neg_bad_geom must count them), 5 = title lookups and worker "
                      "fills use the key one vertex later (every mark a neg_key_miss), 6 = the unsynced mirror guard "
                      "ignored (marks only), 7 = stale bounds used as clean (marks only)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_fill, 262144, "GTA IV/Graphics/Native Renderer",
                      "C1: bounds-table fill budget of the worker, indices per worker frame (a draw over the whole "
                      "budget gets a negative slot)")
    .range(1, 1u << 24)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_z, 1, "GTA IV/Graphics/Native Renderer",
                      "C1: 1 = the far-z plane may separate a box (only for draws without depth clamp); 0 = x / y "
                      "and w < 0 only (a kill switch)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_lite, 0, "GTA IV/Graphics/Native Renderer",
                      "C1 W (with gta4_quest_cull_sh 2 / 3): 1 = the WORKER decides: the "
                      "title path stays as with value 0 (no title test), the worker tests every expanded lean vs0 "
                      "atlas draw against its own bounds table with the bank it uploads, and marks (2) or drops (3: "
                      "not retained, its NdCmd masks carried into the next record) the ones proved outside; 2 = "
                      "COMPARE: the title path as gta4_quest_cull_sh says, the worker evaluates its decision for every "
                      "candidate without acting and compares it with the title's marks and keep classes (div_hard / "
                      "more_hard). 0 = off (today's path)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(uint32_t(kDrawCommandOriginC1Req) == quest_nd::kC1OriginReq);
static_assert(uint32_t(kDrawCommandOriginC1Marked) == quest_nd::kC1OriginMarked);
static_assert(uint32_t(kDrawCommandOriginC1Neg) == quest_nd::kC1OriginNeg);
static_assert(sizeof(QuestShadowFeedbackResult) >= 5 * sizeof(uint32_t));
static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<uint32_t>::is_always_lock_free);
// The title's C1WatchCleanAt walks the renderer's epoch arrays with its own copy of the geometry.
static_assert(quest_nd::kC1WatchSpan == kQuestBufferWatchPhysicalSpan);
static_assert(quest_nd::kC1WatchPageShift == kQuestBufferWatchPageShift);
static_assert(quest_nd::kC1WatchBlockShift == kQuestBufferWatchBlockShift);
static_assert((uint32_t(kDrawCommandOriginCachedReplay) | quest_nd::kC1OriginReq | quest_nd::kC1OriginMarked |
               quest_nd::kC1OriginNeg) < (1u << quest_nd::kC1OriginEpochShift));
// W (7.17): its own origin bit, free in title_commands.h, below the epoch tag.
static_assert((quest_nd::kC1OriginW & (uint32_t(kDrawCommandOriginCachedReplay) | quest_nd::kC1OriginReq |
                                       quest_nd::kC1OriginMarked | quest_nd::kC1OriginNeg)) == 0 &&
              quest_nd::kC1OriginW < (1u << quest_nd::kC1OriginEpochShift));
// COMPARE (7.17): the title's keep class in bits 5..7, free as well, below the epoch tag.
static_assert((quest_nd::kC1OriginTKeepMask &
               (uint32_t(kDrawCommandOriginCachedReplay) | quest_nd::kC1OriginReq | quest_nd::kC1OriginMarked |
                quest_nd::kC1OriginNeg | quest_nd::kC1OriginW | quest_nd::kC1OriginEpochMask)) == 0 &&
              quest_nd::kC1TkCount <= 8);

namespace {
constexpr uint32_t kC1LineFrames = 300;
std::mutex g_c1_shared_mutex;
std::atomic<quest_nd::C1Shared*> g_c1_shared{nullptr};  // allocated once, never freed (the title keeps it)
quest_nd::C1Shared* C1SharedGet(bool create) {
  quest_nd::C1Shared* s = g_c1_shared.load(std::memory_order_acquire);
  if (s || !create) return s;
  std::lock_guard lock(g_c1_shared_mutex);
  s = g_c1_shared.load(std::memory_order_acquire);
  if (!s) {
    s = new quest_nd::C1Shared();
    g_c1_shared.store(s, std::memory_order_release);
  }
  return s;
}
}  // namespace

struct Gta4NativeGraphicsSystem::C1Live {
  quest_nd::C1Shared* shared = nullptr;
  uint32_t mode = 0, check = 0, check_idx = 0, fill = 262144, neg = 0;
  bool z = true;
  uint64_t frame_fill = 0, frame_check = 0;  // this worker frame's scanned indices (fill / check budgets)
  std::vector<std::array<uint64_t, 2>> gens;  // per slot: the VB / IB generation at the fill (gen_drift)
  struct Win {
    uint64_t frames = 0, req = 0, fills = 0, fresh = 0, defer = 0, key_refused = 0, untrusted = 0, evict = 0;
    uint64_t fill_idx = 0, fill_ns = 0;
    std::array<uint64_t, quest_nd::kC1NegWhyCount> neg{};
    uint64_t marked = 0, checked = 0, bad = 0, bad_geom = 0, gen_drift = 0, key_miss = 0, geom_skipped = 0, nobank = 0;
    uint64_t neg_marked = 0, neg_bad = 0, neg_bad_geom = 0, neg_key_miss = 0;
    uint64_t key_epoch = 0, key_miss_evict = 0, proof_race = 0;
  } w;
  std::vector<uint32_t> evict_frame;  // per slot: the title frame of its last eviction (0: never)
  uint32_t logged_bad = 0;
  // W (gta4_quest_cull_sh_lite, C1wFilter below; 7.17). Worker thread only.
  uint32_t lite = 0, check_n = 16, wframe = 0, wepoch_add = 0, wneg = 0;
  uint64_t wframe_fill = 0;  // W's own fill budget of this worker frame (not the Req fills' one)
  bool wveto = false;
  uint64_t watlas = 0;                         // C1PackAtlas of the last NdShtShadowTargets depth surface
  std::unique_ptr<quest_nd::C1Table> wtable;  // the worker's own table (allocated on the first W frame)
  quest_nd::C1FormsMemo wforms;
  quest_nd::C1NegInner wneg_inner;
  std::array<uint64_t, quest_nd::kC1TCount> wc{};    // C1TitleCount of the W decisions (value 1: into the c1 line)
  std::array<uint64_t, quest_nd::kC1TCount> wcmp{};  // ... value 2 (COMPARE: the c1 line's wc=[...], the title's above)
  struct WWin {
    uint64_t seq = 0, timed = 0, ns = 0, fill = 0, defer = 0, race = 0, carry = 0, carry_cut = 0, w_checked = 0;
    uint64_t overlap = 0;
    std::array<uint64_t, quest_nd::kC1wCmpCount> cmp{};
    std::array<uint64_t, quest_nd::kC1KeepCount> cmp_why{};     // div: W's keep reasons
    std::array<uint64_t, quest_nd::kC1TkCount> cmp_more_why{};  // more / more_hard: the title's keep classes
  } ww;
  uint32_t logged_div = 0;  // COMPARE: the first hard divergences (both directions) are logged
};

// ExecuteTitleCommand(kQuestShadowDecision, op kC1OpShared), the title thread: the shared block's address.
bool Gta4NativeGraphicsSystem::C1ExecuteQuery(const void* command, size_t command_size, void* result,
                                              size_t result_size) {
  if (command_size != sizeof(QuestShadowDecisionCommand) || result_size != sizeof(QuestShadowFeedbackResult))
    return false;
  (void)command;  // (the op was read by ExecuteTitleCommand)
  quest_nd::C1Shared* s = C1SharedGet(true);
  QuestShadowFeedbackResult out{};
  const uint64_t p = uint64_t(reinterpret_cast<uintptr_t>(s));
  out.feedback[0] = uint32_t(p);
  out.feedback[1] = uint32_t(p >> 32);
  out.feedback[2] = quest_nd::kC1SharedMagic;
  out.feedback[3] = quest_nd::kC1SharedVersion;
  out.feedback[4] = uint32_t(sizeof(quest_nd::C1Shared));
  std::memcpy(result, &out, sizeof(out));
  NdLog(fmt::format("c1 shared block at {:#x} ({} KiB): title query", p, sizeof(quest_nd::C1Shared) >> 10));
  return true;
}

// Every captured Present (title thread, command_capture_mutex_), after QuestBufferWatchOnPresent: the trust and the
// epoch arrays for the title's next frame. Off (no block yet): one load.
void Gta4NativeGraphicsSystem::C1ProducerPresent() {
  quest_nd::C1Shared* s = C1SharedGet(false);
  if (!s) [[likely]] return;
  const bool ready = buffer_watch_epochs_ready_.load(std::memory_order_acquire);
  // A write through an unwatched alias stamps no epoch: no trust without every alias watched.
  const bool trusted = ready && buffer_watch_active_ && !buffer_watch_validate_ && !g_qws_distrust &&
                       rex::memory::PhysicalWatchAllAliases();
  if (ready) c1_epochs_published_ = true;
  s->page_epochs.store(ready ? buffer_watch_page_epochs_.get() : nullptr, std::memory_order_release);
  s->block_epochs.store(ready ? buffer_watch_block_epochs_.get() : nullptr, std::memory_order_release);
  const uint32_t was = s->trusted.exchange(trusted ? 1u : 0u, std::memory_order_acq_rel);
  if (trusted && !was) s->epoch.fetch_add(1, std::memory_order_acq_rel);  // 7.3: nothing filled untrusted survives
}

// Shutdown: the title stops trusting / using the arrays at its next latch (epoch bumped: no slot of this renderer
// serves a cut again). The destructor (destroying): the arrays the title may still hold the pointers of until that
// latch are leaked instead of freed (once published; ~1.1 MB per renderer lifetime).
void Gta4NativeGraphicsSystem::C1OnShutdown(bool destroying) {
  quest_nd::C1Shared* s = C1SharedGet(false);
  if (!s) [[likely]] return;
  s->trusted.store(0, std::memory_order_release);
  s->page_epochs.store(nullptr, std::memory_order_release);
  s->block_epochs.store(nullptr, std::memory_order_release);
  s->atlas.store(0, std::memory_order_relaxed);
  s->epoch.fetch_add(1, std::memory_order_acq_rel);
  if (destroying && c1_epochs_published_) {
    (void)buffer_watch_page_epochs_.release();
    (void)buffer_watch_block_epochs_.release();
  }
}

// nd_sh_held.inc ShHeldLatch (recorder): a stagger build may not run while the title may drop (the cvar now, or
// a title frame latched with value >= 3 in the last kC1StaggerGapFrames title frames).
bool Gta4NativeGraphicsSystem::C1StaggerBlocked() const {
  if (REXCVAR_GET(gta4_quest_cull_sh) >= 3) return true;
  // W (7.17): a worker frame dropped with value 3 in the last kC1StaggerGapFrames worker frames (drop 0: never).
  if (quest_nd::C1wClockDropRecent(c1w_clock_)) return true;
  const quest_nd::C1Shared* s = C1SharedGet(false);
  return s && quest_nd::C1RecentFrame(s->frame.load(std::memory_order_relaxed),
                                      s->drop_frame.load(std::memory_order_acquire));
}
// ... and a frame that runs (or continues) a stagger build: the title vetoes its candidates for the next
// kC1StaggerGapFrames title frames.
void Gta4NativeGraphicsSystem::C1NoteStagger() {
  // W (7.17): the worker vetoes its candidates for kC1StaggerGapFrames worker frames (the worker clock runs at every
  // Present, W on or not).
  quest_nd::C1wClockNoteStagger(c1w_clock_);
  quest_nd::C1Shared* s = C1SharedGet(false);
  if (!s) [[likely]] return;
  s->stagger_frame.store(std::max<uint32_t>(s->frame.load(std::memory_order_relaxed), 1u), std::memory_order_release);
}

// The worker's key of a draw (nd_c1_live.h C1MakeKey from the command; decl_epoch 0 as the title's).
namespace {
template <typename Command, typename State>
uint8_t C1WorkerKeyOf(const Command& c, const DrawIndexedPrimitiveCommand& d, const State& st,
                      quest_nd::C1BoundsKey& k, uint32_t& pos_stream) {
  const auto* decl = st.vertex_declaration_resource.get();
  quest_nd::C1DeclPos pos;
  if (decl) pos = quest_nd::C1FindPosition(decl->elements.data(), decl->elements.size());
  if (st.vertex_shader_resource && st.vertex_shader_resource->uses_vertex_index) return quest_nd::kC1KeyDecl;
  pos_stream = pos.stream;
  quest_nd::C1DrawArgs a;
  a.prim = d.primitive_type;
  a.start = d.start_index;
  a.count = d.index_count;
  a.base_vertex = d.base_vertex;
  a.restart = d.primitive_restart_enabled != 0;
  a.restart_index = d.primitive_restart_index;
  quest_nd::C1BufView vb, ib;
  uint32_t offset = 0, stride = 0;
  if (pos.found && pos.stream < c.vertex_buffers.size() && c.vertex_buffers[pos.stream]) {
    const auto& r = *c.vertex_buffers[pos.stream];
    vb = {r.handle, r.guest_address, r.guest_size, r.flags};
    offset = st.vertex_streams[pos.stream].offset;
    stride = st.vertex_streams[pos.stream].stride;
  }
  if (c.index_buffer) {
    const auto& r = *c.index_buffer;
    ib = {r.handle, r.guest_address, r.guest_size, r.flags};
  }
  return quest_nd::C1MakeKey(a, decl ? decl->handle : 0u, pos, offset, stride, vb, ib, k);
}
}  // namespace

// The worker sees a Present (before it is processed): the line, the latch, the frame budgets. Off: one cvar read
// (+ the W clock's load / store).
// (by design) This runs before the Present's own lean span is expanded: the tail of frame N (its records after the
// Present command in the span) is tested with the latch of frame N + 1 (wframe, budgets, veto, mode); the veto /
// refusal windows are 16 frames, the picture does not depend on it.
void Gta4NativeGraphicsSystem::C1WorkerPresent() {
  // W (7.17): the worker-frame clock of the stagger handshake runs at every Present.
  quest_nd::C1wClockTick(c1w_clock_);
  const uint32_t mode = REXCVAR_GET(gta4_quest_cull_sh);
  if (mode < 2) [[likely]] {
    c1w_on_ = false;
    if (c1_worker_on_) {
      c1_worker_on_ = false;
      c1_live_.reset();
    }
    return;
  }
  // W (gta4_quest_cull_sh_lite != 0): the worker makes the block itself (the producer's trust latch runs on it).
  const uint32_t lite = REXCVAR_GET(gta4_quest_cull_sh_lite);
  quest_nd::C1Shared* s = C1SharedGet(lite != 0);
  if (!s) return;  // (the title has not asked yet)
  if (!c1_live_) {
    c1_live_ = std::make_shared<C1Live>();
    c1_live_->shared = s;
    c1_live_->gens.assign(quest_nd::kC1Slots, {0, 0});
    c1_live_->evict_frame.assign(quest_nd::kC1Slots, 0u);
    NdLog("c1 on: title-side cull of the vs0 shadow occluders outside the atlas clip volume (gta4_quest_cull_sh >= 2)");
  }
  C1Live& l = *c1_live_;
  ++l.w.frames;
  if (l.w.frames >= kC1LineFrames) {
    std::array<uint64_t, quest_nd::kC1TCount> t{};
    for (uint32_t i = 0; i < quest_nd::kC1TCount; ++i)
      t[i] = s->title_counts[i].exchange(0, std::memory_order_relaxed);
    const bool w_line = l.lite != 0 || l.ww.seq != 0;  // W (7.17): its decisions (value 1) and its own fields
    std::string wtail;
    if (w_line) {
      for (uint32_t i = 0; i < quest_nd::kC1TCount; ++i) t[i] += l.wc[i];
      std::string why, more_why;
      for (uint8_t k = 0; k < quest_nd::kC1KeepCount; ++k)
        if (l.ww.cmp_why[k]) why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_nd::C1KeepName(k), l.ww.cmp_why[k]);
      for (uint8_t k = 0; k < quest_nd::kC1TkCount; ++k)
        if (l.ww.cmp_more_why[k])
          more_why += fmt::format("{}{}:{}", more_why.empty() ? "" : ",", quest_nd::C1TKeepClassName(k),
                                  l.ww.cmp_more_why[k]);
      const auto& c = l.ww.cmp;
      const auto& wc = l.wcmp;
      wtail = fmt::format(
          " | lite={} w_ns={:.0f} w_timed={} w_fill={} w_defer={} w_race={} carry={} carry_cut={} w_checked={} "
          "w_overlap={} | cmp agree={} more={} more_hard={} unseen={} div={} div_hard={} div_why=[{}] more_why=[{}] "
          "wc=[cand:{},hit:{},miss:{},stale:{},negslot:{},fill:{},memo:{}]",
          l.lite, l.ww.timed ? double(l.ww.ns) / double(l.ww.timed) : 0.0, l.ww.timed, l.ww.fill, l.ww.defer,
          l.ww.race, l.ww.carry, l.ww.carry_cut, l.ww.w_checked, l.ww.overlap, c[quest_nd::kC1wCmpAgree],
          c[quest_nd::kC1wCmpMore], c[quest_nd::kC1wCmpMoreHard], c[quest_nd::kC1wCmpUnseen],
          c[quest_nd::kC1wCmpDiv] + c[quest_nd::kC1wCmpDivHard], c[quest_nd::kC1wCmpDivHard], why, more_why,
          wc[quest_nd::kC1TCand], wc[quest_nd::kC1THit], wc[quest_nd::kC1TMiss], wc[quest_nd::kC1TStale],
          wc[quest_nd::kC1TNegSlot], wc[quest_nd::kC1TReq], wc[quest_nd::kC1TFormsMemo]);
    }
    const double tf = t[quest_nd::kC1TFrames] ? double(t[quest_nd::kC1TFrames]) : 1.0;
    const double wf = double(l.w.frames);
    const uint64_t looked = t[quest_nd::kC1THit] + t[quest_nd::kC1TMiss] + t[quest_nd::kC1TStale] +
                            t[quest_nd::kC1TNegSlot] + t[quest_nd::kC1TTorn];
    std::string keep, neg;
    for (uint8_t k = 0; k < quest_nd::kC1KeepCount; ++k)
      keep += fmt::format("{}{}:{}", k ? "," : "", quest_nd::C1KeepName(k), t[quest_nd::kC1TKeep + k]);
    static constexpr const char* kNegNames[quest_nd::kC1NegWhyCount] = {"-", "unwatched", "budget", "scan"};
    for (uint32_t k = 1; k < quest_nd::kC1NegWhyCount; ++k)
      neg += fmt::format("{}{}:{}", k > 1 ? "," : "", kNegNames[k], l.w.neg[k]);
    NdLog(fmt::format(
        "c1 frames={} mode={} check={} neg={} cand={:.1f} hit={:.1f}% miss={:.1f} stale={:.1f} marked={:.1f} keep=[{}] "
        "fill_idx={:.0f} fill_us={:.1f} evict={} | dropped={:.1f} check_pass={} req={:.1f} negslot={} torn={} "
        "notrust_f={} | wk frames={} wk_req={} fills={} fresh={} defer={} neg=[{}] key_refused={} untrusted={} | check "
        "wk_marked={} checked={} bad={} bad_geom={} gen_drift={} key_miss={} geom_skipped={} nobank={} neg_marked={} "
        "lost_dirty={} (of {}) key_epoch={} key_miss_evict={} proof_race={} | neg_inner={} neg_cross={} neg_fake={} "
        "neg_key={} neg_unsync={} neg_stale={} neg_bad={} neg_bad_geom={} neg_key_miss={} | veto_f={} memo={}",
        t[quest_nd::kC1TFrames], l.mode, l.check, l.neg, double(t[quest_nd::kC1TCand]) / tf,
        looked ? 100.0 * double(t[quest_nd::kC1THit]) / double(looked) : 0.0, double(t[quest_nd::kC1TMiss]) / tf,
        double(t[quest_nd::kC1TStale]) / tf, double(t[quest_nd::kC1TMarked]) / tf, keep, double(l.w.fill_idx) / wf,
        double(l.w.fill_ns) / 1000.0 / wf, l.w.evict, double(t[quest_nd::kC1TDropped]) / tf,
        t[quest_nd::kC1TCheckPass], double(t[quest_nd::kC1TReq]) / tf, t[quest_nd::kC1TNegSlot],
        t[quest_nd::kC1TTorn], t[quest_nd::kC1TNotTrusted], l.w.frames, l.w.req, l.w.fills, l.w.fresh, l.w.defer, neg,
        l.w.key_refused, l.w.untrusted, l.w.marked, l.w.checked, l.w.bad, l.w.bad_geom, l.w.gen_drift, l.w.key_miss,
        l.w.geom_skipped, l.w.nobank, l.w.neg_marked, t[quest_nd::kC1TLostDirty], t[quest_nd::kC1TLostChecked],
        l.w.key_epoch, l.w.key_miss_evict, l.w.proof_race, t[quest_nd::kC1TNegInner], t[quest_nd::kC1TNegCross],
        t[quest_nd::kC1TNegFake], t[quest_nd::kC1TNegKey], t[quest_nd::kC1TNegUnsync], t[quest_nd::kC1TNegStale],
        l.w.neg_bad, l.w.neg_bad_geom, l.w.neg_key_miss, t[quest_nd::kC1TVetoFrames], t[quest_nd::kC1TFormsMemo]) +
          wtail);
    l.w = C1Live::Win{};
    l.ww = C1Live::WWin{};
    l.wc = {};
    l.wcmp = {};
  }
  l.mode = mode;
  l.check = REXCVAR_GET(gta4_quest_cull_sh_check);
  l.check_idx = REXCVAR_GET(gta4_quest_cull_sh_check_idx);
  l.fill = REXCVAR_GET(gta4_quest_cull_sh_fill);
  l.neg = REXCVAR_GET(gta4_quest_cull_sh_neg);
  l.z = REXCVAR_GET(gta4_quest_cull_sh_z) != 0;
  l.frame_fill = 0;
  l.frame_check = 0;
  l.wframe_fill = 0;
  c1_worker_on_ = true;
  // W (7.17): the latch of the next frame.
  l.check_n = std::max<uint32_t>(REXCVAR_GET(gta4_quest_cull_sh_check_n), 1u);
  if (lite) {
    if (!l.wtable) {
      l.wtable = std::make_unique<quest_nd::C1Table>();
      NdLog(fmt::format("c1 W on: the worker tests the expanded lean vs0 atlas draws itself (gta4_quest_cull_sh_lite "
                        "{}, own table {} KiB)",
                        lite, sizeof(quest_nd::C1Table) >> 10));
    }
    if (lite != l.lite || l.neg != l.wneg) ++l.wepoch_add;  // a new W mode / negative control: a new W epoch
    l.lite = lite;
    l.wneg = l.neg;
    l.wframe = quest_nd::C1wClockNow(c1w_clock_);
    // the veto; with value 3 the drop frame (the recorder refuses a stagger build for 16 worker frames)
    l.wveto = quest_nd::C1wClockLatch(c1w_clock_, lite == 1 && mode >= 3);
    l.wneg_inner.Reset();
    if (lite == 1) {
      ++l.wc[quest_nd::kC1TFrames];
      if (!s->trusted.load(std::memory_order_acquire)) ++l.wc[quest_nd::kC1TNotTrusted];
      if (l.wveto) ++l.wc[quest_nd::kC1TVetoFrames];
    }
  } else {
    l.lite = 0;
  }
  c1w_on_ = lite != 0;
}

// retain_assembled, every retained command while value >= 2 (worker thread).
void Gta4NativeGraphicsSystem::C1WorkerNote(const NativeCommand& c) {
  C1Live* lp = c1_live_.get();
  if (!lp || c.type != CommandType::kDrawIndexedPrimitive || !c.pipeline_state ||
      c.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return;
  C1Live& l = *lp;
  quest_nd::C1Shared& s = *l.shared;
  const NativePipelineState& st = *c.pipeline_state;
  // The atlas: the depth surface of the shadow-map target (NdShtShadowTargets), for the title's d0 and o_max.
  if (NdShtShadowTargets(st.render_targets[0], st.depth_stencil)) {
    const uint64_t a = quest_nd::C1PackAtlas(st.depth_stencil.handle, st.depth_stencil.width, st.depth_stencil.height);
    if (s.atlas.load(std::memory_order_relaxed) != a) s.atlas.store(a, std::memory_order_relaxed);
  }
  DrawIndexedPrimitiveCommand d{};
  std::memcpy(&d, c.bytes.data(), sizeof(d));
  const uint32_t o = d.origin_flags;
  if (!(o & (quest_nd::kC1OriginReq | quest_nd::kC1OriginMarked))) [[likely]] return;
  const uint32_t epoch = s.epoch.load(std::memory_order_acquire);
  const uint32_t frame = s.frame.load(std::memory_order_relaxed);
  quest_nd::C1BoundsKey k;
  uint32_t ps = 0;
  const uint8_t key_why = C1WorkerKeyOf(c, d, st, k, ps);
  quest_nd::C1PackedKey pk;
  const bool keyed = key_why == quest_nd::kC1KeyOk && quest_nd::C1PackKey(k, pk);
  const uint32_t hash = keyed ? quest_nd::C1PackedHash(pk) : 0u;
  const auto vb_ref = keyed ? c.vertex_buffers[ps].get() : nullptr;
  const auto ib_ref = keyed ? c.index_buffer.get() : nullptr;
  const bool epochs = buffer_watch_epochs_ready_.load(std::memory_order_acquire);
  // The proof with the physical address computed here from the resource's guest address.
  const auto proof = [&](const NativeBufferResource& r, uint64_t& serial, uint32_t& physical) -> uint8_t {
    serial = __atomic_load_n(&r.quest_watch_serial, __ATOMIC_ACQUIRE);
    physical = __atomic_load_n(&r.quest_watch_physical, __ATOMIC_RELAXED);
    if (!epochs) return quest_nd::kC1ProofNone;
    uint32_t expected = 0;
    if (memory_ && serial) {
      rex::memory::BaseHeap* heap = memory_->LookupHeap(r.guest_address);
      const uint32_t p = heap ? memory_->GetPhysicalAddress(r.guest_address) : UINT32_MAX;
      expected = p == UINT32_MAX ? 0u : p;
    }
    return quest_nd::C1ProofCheck(serial, physical, expected);
  };
  // Scan the captured payload of this draw (NdCensusBounds rules but the C1 flags; nd_c1_clip.h C1Scan) with key kk.
  const auto scan = [&](const quest_nd::C1BoundsKey& kk) {
    const std::vector<uint8_t>& vp = vb_ref->payload;
    const std::vector<uint8_t>& ip = ib_ref->payload;
    return quest_nd::C1Scan(vp.data(), vp.size(), kk.stream_offset, kk.stride, kk.pos_offset, true, ip.data(),
                            ip.size(), kk.ib_32 != 0, kk.start, kk.count, kk.base_vertex, kk.prim, kk.restart != 0,
                            kk.restart_index);
  };

  // ---- fill (kC1OriginReq)
  if (o & quest_nd::kC1OriginReq) {
    ++l.w.req;
    // neg 5: the fill of the key one vertex later (the title looks that one up).
    quest_nd::C1BoundsKey kf = k;
    quest_nd::C1PackedKey pf = pk;
    bool keyed_fill = keyed;
    if (keyed && l.neg == 5) {
      quest_nd::C1NegKeyShift(kf);
      keyed_fill = quest_nd::C1PackKey(kf, pf);
    }
    const uint32_t hf = keyed_fill ? quest_nd::C1PackedHash(pf) : 0u;
    if (!keyed_fill) {
      ++l.w.key_refused;
    } else if (!s.trusted.load(std::memory_order_acquire)) {
      ++l.w.untrusted;  // 7.3: no fill while the watch is not trusted
    } else {
      quest_nd::C1Entry cur;
      uint32_t slot = 0;
      const quest_nd::C1FindResult found = quest_nd::C1Find(s.table, pf, hf, epoch, cur, slot);
      uint64_t vser = 0, iser = 0;
      uint32_t vphys = 0, iphys = 0;
      const uint8_t vproof = proof(*vb_ref, vser, vphys), iproof = proof(*ib_ref, iser, iphys);
      const bool watched = vproof == quest_nd::kC1ProofOk && iproof == quest_nd::kC1ProofOk;
      const bool racing = vproof == quest_nd::kC1ProofRace || iproof == quest_nd::kC1ProofRace;
      bool fresh = false;
      if (found == quest_nd::kC1FindHit) {
        if (cur.state == quest_nd::kC1SlotNeg) fresh = frame < cur.retry;
        else fresh = watched && cur.vb_serial == vser && cur.ib_serial == iser &&
                QuestBufferWatchCleanAt(vser, vphys, kf.vb_size) && QuestBufferWatchCleanAt(iser, iphys, kf.ib_size);
      }
      const uint64_t need = std::min<uint64_t>(kf.count, quest_nd::kC1MaxScan);
      if (fresh) {
        ++l.w.fresh;
      } else if (racing) {
        ++l.w.proof_race;  // a proof being re-written right now: no slot (the title asks again)
      } else if (need <= l.fill && l.frame_fill + need > l.fill) {
        ++l.w.defer;  // the rest of this frame's budget is spent: a later frame (the title asks again)
      } else {
        quest_nd::C1Entry e;
        e.key = pf;
        e.hash = hf;
        e.epoch = epoch;
        e.fill = frame;
        e.retry = frame + quest_nd::kC1NegRetryFrames;
        if (!watched) {
          e.state = quest_nd::kC1SlotNeg;
          e.neg_why = quest_nd::kC1NegUnwatched;
        } else if (need > l.fill) {
          e.state = quest_nd::kC1SlotNeg;
          e.neg_why = quest_nd::kC1NegBudget;
        } else {
          const auto t0 = std::chrono::steady_clock::now();
          const quest_nd::C1Bounds b = scan(kf);
          l.w.fill_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now() - t0)
                                      .count());
          l.frame_fill += need;
          l.w.fill_idx += need;
          if (!b.usable()) {
            e.state = quest_nd::kC1SlotNeg;
            e.neg_why = quest_nd::kC1NegScan;
          } else {
            e.state = quest_nd::kC1SlotPos;
            for (int i = 0; i < 3; ++i) {
              e.mn[i] = b.mn[i];
              e.mx[i] = b.mx[i];
            }
            e.vb_serial = vser;
            e.ib_serial = iser;
            e.vb_phys = vphys;
            e.ib_phys = iphys;
          }
        }
        if (e.state == quest_nd::kC1SlotNeg) ++l.w.neg[e.neg_why];
        bool evicted = false;
        const uint32_t at = quest_nd::C1Insert(s.table, e, evicted);
        l.gens[at] = {vb_ref->generation, ib_ref->generation};
        if (evicted) l.evict_frame[at] = std::max<uint32_t>(frame, 1u);
        l.w.evict += evicted;
        ++l.w.fills;
      }
    }
  }

  // ---- check (kC1OriginMarked, check 1)
  if (!(o & quest_nd::kC1OriginMarked)) return;
  ++l.w.marked;
  const bool neg_mark = (o & quest_nd::kC1OriginNeg) != 0;
  if (neg_mark) ++l.w.neg_marked;
  if (!l.check) return;
  ++l.w.checked;
  uint64_t& bad = neg_mark ? l.w.neg_bad : l.w.bad;
  uint64_t& bad_geom = neg_mark ? l.w.neg_bad_geom : l.w.bad_geom;
  const uint64_t atlas = s.atlas.load(std::memory_order_relaxed);
  const bool bindings_ok = st.vertex_shader_resource && st.vertex_shader_resource->hash == quest_nd::kC1Vs0Hash &&
                           !st.pixel_shader && !st.pixel_shader_resource && st.render_targets[0].handle == 0 &&
                           st.depth_stencil.handle == uint32_t(atlas) && st.depth_stencil.handle != 0;
  if (!bindings_ok) {
    ++bad;
    if (l.logged_bad++ < 16)
      NdLog(fmt::format("c1 BAD binding: vs={:016X} ps={:08X}/{} rt0={:08X} ds={:08X} atlas={:08X} origin={:#x}",
                        st.vertex_shader_resource ? st.vertex_shader_resource->hash : 0, st.pixel_shader,
                        st.pixel_shader_resource != nullptr, st.render_targets[0].handle, st.depth_stencil.handle,
                        uint32_t(atlas), o));
  }
  if (!keyed) {
    ++bad_geom;  // (a marked draw the worker cannot even key: never provably outside)
    return;
  }
  // Its own (true) key in the title's epoch; an epoch that moved on, or a chain that lost a slot to eviction in the
  // last 4 title frames, is no evidence of a mirror divergence.
  const uint32_t tepoch = quest_nd::C1EpochOfTag(epoch, o);
  quest_nd::C1Entry cur;
  uint32_t slot = 0;
  if (o & quest_nd::kC1OriginW) {
    ++l.ww.w_checked;  // W (7.17): the worker's own key in its own table: no title key to check (bindings, geometry)
  } else if (tepoch != epoch) {
    ++l.w.key_epoch;
  } else if (quest_nd::C1Find(s.table, pk, hash, tepoch, cur, slot) != quest_nd::kC1FindHit) {
    bool evicted_recently = false;
    for (uint32_t i = 0; i < quest_nd::kC1Probe; ++i) {
      const uint32_t ef = l.evict_frame[(hash + i) & quest_nd::kC1SlotMask];
      evicted_recently = evicted_recently || (ef != 0 && frame - ef <= 4);
    }
    if (evicted_recently) ++l.w.key_miss_evict;
    else ++(neg_mark ? l.w.neg_key_miss : l.w.key_miss);
  } else if (l.gens[slot][0] != vb_ref->generation || l.gens[slot][1] != ib_ref->generation) {
    ++l.w.gen_drift;
  }
  const uint64_t need = std::min<uint64_t>(k.count, quest_nd::kC1MaxScan);
  if (l.check_idx && l.frame_check + need > l.check_idx) {
    ++l.w.geom_skipped;
    return;
  }
  l.frame_check += need;
  const quest_nd::C1Bounds b = scan(k);
  // The bank the worker delivers with this draw: only the registers the position reads.
  float regs[256 * 4];
  const auto* vc = c.shader_state ? c.shader_state->vertex_constants.get() : nullptr;
  const NdAfBankSrc bank = NdAfBankFrom(vc, 64 * 16);
  if (!bank) {
    ++l.w.nobank;
    ++bad_geom;
    return;
  }
  for (const uint32_t reg : {0u, 1u, 2u, 3u, 56u, 57u, 60u, 61u, 62u, 63u}) NdC1bReg(bank, reg, &regs[reg * 4]);
  const uint32_t need_regs = quest_nd::C1Vs0RegsNeeded(regs[56 * 4 + 1]);
  if (need_regs > 64) {
    const NdAfBankSrc bank2 = NdAfBankFrom(vc, need_regs * 16);
    if (!bank2) {
      ++l.w.nobank;
      ++bad_geom;
      return;
    }
    NdC1bReg(bank2, need_regs - 1, &regs[(need_regs - 1) * 4]);
  }
  quest_nd::C1Params prm;
  prm.z_test = quest_nd::C1ZTest(c.fixed_function_state.clip_control, l.z);
  const uint32_t side = std::min(st.depth_stencil.width, st.depth_stencil.height);
  prm.o_max = side ? 1.0 / double(side) : 1.0;
  const quest_nd::C1Decision dec = b.usable() ? quest_nd::C1Decide(regs, b.mn, b.mx, prm, 0) : quest_nd::C1Decision{};
  if (!b.usable() || dec.keep != quest_nd::kC1KeepCount) ++bad_geom;
}

// --------------------------------------------------------------------------------------------------- W --
// gta4_quest_cull_sh_lite (7.17; std-only nd_c1_live.h C1wDecide / C1wCarry*). The lean expansion loop
// (graphics_system.cpp, after QuestLeanExpandRecord, before NdAfWorkerWriteLean and retain_assembled) calls this for
// every expanded record while c1w_on_ or a mask carry is pending. true = the record is dropped (value 1 with
// gta4_quest_cull_sh 3): it is never retained -- the frame the recorder gets is the one a title drop would have
// given -- and its NdCmd masks are carried into the next expanded record. Value 1 + 2: proved-outside draws are sent
// with kC1OriginMarked | kC1OriginW (the check-1 re-test and O-C1 run on them as on the title's marks). Value 2
// (COMPARE): nothing is marked or dropped by W; its decision is compared with the title's mark of the same draw.
bool Gta4NativeGraphicsSystem::C1wFilter(NativeCommand& c) {
  static_assert(NdCmd::kMasksValid == quest_nd::kC1wMasksValid && NdCmd::kBoolChanged == quest_nd::kC1wBoolChanged &&
                NdCmd::kBoolDirty == quest_nd::kC1wBoolDirty);
  C1Live* const lp = c1_live_.get();
  const uint32_t lean_frame = uint32_t(c.quest_lean_record >> 32);
  if (c1w_carry_.pending) [[unlikely]] {
    const uint32_t how = quest_nd::C1wCarryApply(c1w_carry_, c.nd_cmd, lean_frame);
    if (lp && how == 1) ++lp->ww.carry;
    if (lp && how == 2) ++lp->ww.carry_cut;
  }
  if (!c1w_on_ || !lp || c.type != CommandType::kDrawIndexedPrimitive || !c.pipeline_state ||
      c.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return false;
  C1Live& l = *lp;
  quest_nd::C1Shared& s = *l.shared;
  const NativePipelineState& st = *c.pipeline_state;
  // The atlas: the depth surface of the shadow-map target (as C1WorkerNote publishes it for the title).
  if (NdShtShadowTargets(st.render_targets[0], st.depth_stencil)) {
    l.watlas = quest_nd::C1PackAtlas(st.depth_stencil.handle, st.depth_stencil.width, st.depth_stencil.height);
    // (published as C1WorkerNote does: the check-1 binding test of a W mark compares with it, even when every atlas
    // draw of a frame is dropped)
    if (s.atlas.load(std::memory_order_relaxed) != l.watlas) s.atlas.store(l.watlas, std::memory_order_relaxed);
  }
  // A candidate, as the title's (QuestC1Draw: depth = the atlas, no RT0, a vs0 VS), from the draw's own state.
  const auto* const vs = st.vertex_shader_resource;
  if (!vs || vs->hash != quest_nd::kC1Vs0Hash || st.render_targets[0].handle != 0 || !st.depth_stencil.handle ||
      st.depth_stencil.handle != uint32_t(l.watlas))
    return false;
  const bool compare = l.lite == 2;
  uint64_t* const cnt = compare ? l.wcmp.data() : l.wc.data();
  const bool timed = (++l.ww.seq & 15u) == 0;  // the cost, sampled 1 / 16 (w_ns)
  const auto t0 = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  ++cnt[quest_nd::kC1TCand];
  DrawIndexedPrimitiveCommand d{};
  std::memcpy(&d, c.bytes.data(), sizeof(d));
  const uint32_t epoch = s.epoch.load(std::memory_order_acquire) + l.wepoch_add;
  const uint32_t wneg = compare ? 0u : l.neg;
  uint32_t hash = 0;
  const auto keep_only = [](uint8_t why) {
    quest_nd::C1wOutcome o;
    o.dec.keep = why;
    return o;
  };
  const auto evaluate = [&]() -> quest_nd::C1wOutcome {
    const uint32_t width = uint32_t(l.watlas >> 32) & 0xFFFFu, height = uint32_t(l.watlas >> 48) & 0xFFFFu;
    if (!width || !height) return keep_only(quest_nd::kC1KeepAtlas);
    if (l.wveto) return keep_only(quest_nd::kC1KeepVeto);  // (a stagger build substitutes the bank)
    if (st.pixel_shader || st.pixel_shader_resource) return keep_only(quest_nd::kC1KeepVs);
    quest_nd::C1BoundsKey k;
    uint32_t ps = 0;
    const uint8_t why = C1WorkerKeyOf(c, d, st, k, ps);
    if (why != quest_nd::kC1KeyOk)
      return keep_only(why == quest_nd::kC1KeyPrim                                    ? quest_nd::kC1KeepPrim
                       : (why == quest_nd::kC1KeyStream || why == quest_nd::kC1KeyIb) ? quest_nd::kC1KeepPosStream
                                                                                     : quest_nd::kC1KeepDecl);
    const NativeBufferResource& vbr = *c.vertex_buffers[ps];
    const NativeBufferResource& ibr = *c.index_buffer;
    // The title refuses a locked or empty VB / IB (C1DecodeBuffer of the object words): so does W.
    if ((vbr.flags & 0xF00u) || (ibr.flags & 0xF00u) || !vbr.guest_address || !vbr.guest_size ||
        !ibr.guest_address || !ibr.guest_size)
      return keep_only(quest_nd::kC1KeepPosStream);
    quest_nd::C1PackedKey pk;
    if (!quest_nd::C1PackKey(k, pk)) return keep_only(quest_nd::kC1KeepDecl);
    hash = quest_nd::C1PackedHash(pk);
    const bool epochs = buffer_watch_epochs_ready_.load(std::memory_order_acquire);
    const bool trusted = epochs && s.trusted.load(std::memory_order_acquire) != 0;
    const auto clean = [&](const quest_nd::C1Entry& e) {
      return QuestBufferWatchCleanAt(e.vb_serial, e.vb_phys, k.vb_size) &&
             QuestBufferWatchCleanAt(e.ib_serial, e.ib_phys, k.ib_size);
    };
    // The proof with the physical address computed here (as C1WorkerNote's fill).
    const auto proof = [&](const NativeBufferResource& r, uint64_t& serial, uint32_t& physical) -> uint8_t {
      serial = __atomic_load_n(&r.quest_watch_serial, __ATOMIC_ACQUIRE);
      physical = __atomic_load_n(&r.quest_watch_physical, __ATOMIC_RELAXED);
      if (!epochs) return quest_nd::kC1ProofNone;
      uint32_t expected = 0;
      if (memory_ && serial) {
        rex::memory::BaseHeap* heap = memory_->LookupHeap(r.guest_address);
        const uint32_t p = heap ? memory_->GetPhysicalAddress(r.guest_address) : UINT32_MAX;
        expected = p == UINT32_MAX ? 0u : p;
      }
      return quest_nd::C1ProofCheck(serial, physical, expected);
    };
    // The fill of the Req path (C1WorkerNote), now and into the worker's own table.
    const auto fill = [&](quest_nd::C1Entry& e, uint32_t& slot) -> uint8_t {
      uint64_t vser = 0, iser = 0;
      uint32_t vphys = 0, iphys = 0;
      const uint8_t vproof = proof(vbr, vser, vphys), iproof = proof(ibr, iser, iphys);
      if (vproof == quest_nd::kC1ProofRace || iproof == quest_nd::kC1ProofRace) {
        ++l.ww.race;
        return quest_nd::kC1wFillRace;
      }
      const bool watched = vproof == quest_nd::kC1ProofOk && iproof == quest_nd::kC1ProofOk;
      const uint64_t need = std::min<uint64_t>(k.count, quest_nd::kC1MaxScan);
      if (need <= l.fill && l.wframe_fill + need > l.fill) {
        ++l.ww.defer;
        return quest_nd::kC1wFillDefer;
      }
      ++l.ww.fill;
      quest_nd::C1Entry n;
      n.key = pk;
      n.hash = hash;
      n.epoch = epoch;
      n.fill = l.wframe;
      n.retry = l.wframe + quest_nd::kC1NegRetryFrames;
      if (!watched) {
        n.state = quest_nd::kC1SlotNeg;
        n.neg_why = quest_nd::kC1NegUnwatched;
      } else if (need > l.fill) {
        n.state = quest_nd::kC1SlotNeg;
        n.neg_why = quest_nd::kC1NegBudget;
      } else {
        const auto f0 = std::chrono::steady_clock::now();
        const std::vector<uint8_t>& vp = vbr.payload;
        const std::vector<uint8_t>& ip = ibr.payload;
        const quest_nd::C1Bounds b =
            quest_nd::C1Scan(vp.data(), vp.size(), k.stream_offset, k.stride, k.pos_offset, true, ip.data(), ip.size(),
                             k.ib_32 != 0, k.start, k.count, k.base_vertex, k.prim, k.restart != 0, k.restart_index);
        l.wframe_fill += need;
        if (!compare) {
          l.w.fill_ns += uint64_t(
              std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - f0).count());
          l.w.fill_idx += need;
        }
        if (!b.usable()) {
          n.state = quest_nd::kC1SlotNeg;
          n.neg_why = quest_nd::kC1NegScan;
        } else {
          n.state = quest_nd::kC1SlotPos;
          for (int i = 0; i < 3; ++i) {
            n.mn[i] = b.mn[i];
            n.mx[i] = b.mx[i];
          }
          n.vb_serial = vser;
          n.ib_serial = iser;
          n.vb_phys = vphys;
          n.ib_phys = iphys;
        }
      }
      bool evicted = false;
      slot = quest_nd::C1Insert(*l.wtable, n, evicted);
      if (!compare) {
        if (n.state == quest_nd::kC1SlotNeg) ++l.w.neg[n.neg_why];
        l.w.evict += evicted;
        ++l.w.fills;
      }
      e = n;
      return quest_nd::kC1wFilled;
    };
    // The bank the recorder uploads with this draw: only the registers the position reads.
    float regs[256 * 4];
    const auto bank = [&]() -> const float* {
      const auto* vc = c.shader_state ? c.shader_state->vertex_constants.get() : nullptr;
      const NdAfBankSrc b = NdAfBankFrom(vc, 64 * 16);
      if (!b) return nullptr;
      for (const uint32_t reg : {0u, 1u, 2u, 3u, 56u, 57u, 60u, 61u, 62u, 63u}) NdC1bReg(b, reg, &regs[reg * 4]);
      const uint32_t need_regs = quest_nd::C1Vs0RegsNeeded(regs[56 * 4 + 1]);
      if (need_regs > 64) {
        const NdAfBankSrc b2 = NdAfBankFrom(vc, need_regs * 16);
        if (!b2) return nullptr;
        NdC1bReg(b2, need_regs - 1, &regs[(need_regs - 1) * 4]);
      }
      return regs;
    };
    quest_nd::C1Params prm;
    prm.z_test = quest_nd::C1ZTest(c.fixed_function_state.clip_control, l.z);  // after the worker's clamp edit
    prm.o_max = 1.0 / double(std::min(width, height));
    return quest_nd::C1wDecide(*l.wtable, pk, hash, epoch, l.wframe, trusted, fill, clean, bank, prm, wneg, l.wforms,
                               cnt);
  };
  const quest_nd::C1wOutcome out = evaluate();
  const bool outside = out.dec.keep == quest_nd::kC1KeepCount;
  const uint32_t o = d.origin_flags;
  if (compare) {
    // Both directions: div / div_hard (the title marked, W keeps) and more / more_hard (W outside, the title kept:
    // its keep class in origin bits 5..7 while it latched value 2).
    const uint8_t r = quest_nd::C1wCompare(outside, out.dec.keep, o, l.neg);
    ++l.ww.cmp[r];
    if (r == quest_nd::kC1wCmpDiv || r == quest_nd::kC1wCmpDivHard) ++l.ww.cmp_why[out.dec.keep];
    if (r == quest_nd::kC1wCmpMore || r == quest_nd::kC1wCmpMoreHard)
      ++l.ww.cmp_more_why[quest_nd::C1TKeepClassOfOrigin(o)];
    if ((r == quest_nd::kC1wCmpDivHard || r == quest_nd::kC1wCmpMoreHard) && l.logged_div++ < 16)
      NdLog(fmt::format("c1 W COMPARE div: {} origin={:#x} hash={:08X} count={} first={} margin={:.6g} eps={:.6g}",
                        r == quest_nd::kC1wCmpDivHard
                            ? fmt::format("the title marked, W keeps ({})", quest_nd::C1KeepName(out.dec.keep))
                            : fmt::format("W outside, the title kept ({})",
                                          quest_nd::C1TKeepClassName(quest_nd::C1TKeepClassOfOrigin(o))),
                        o, hash, d.index_count, out.dec.r.first,
                        out.dec.r.first < quest_nd::kC1PlaneCount ? out.dec.r.margin[out.dec.r.first] : 0.0,
                        out.dec.r.first < quest_nd::kC1PlaneCount ? out.dec.r.eps[out.dec.r.first] : 0.0));
  }
  // What to do (std-only, nd_c1_live.h C1wAct): mark, drop, negative controls, the overlap with the title's own C1
  // bits right after a 0 -> 1 switch.
  const quest_nd::C1wAction act = quest_nd::C1wAct(
      out, compare, l.mode, l.neg, l.check != 0, o,
      [&] { return l.wneg_inner.Pick(l.wforms.forms.a0, d.index_count); },
      [&] { return quest_nd::C1CheckPick(hash, l.wframe, l.check_n); });
  for (const uint32_t k : act.count)
    if (k < quest_nd::kC1TCount) ++cnt[k];
  l.ww.overlap += act.overlap;
  const bool drop = act.drop;
  if (act.mark) {
    d.origin_flags |= act.mark | quest_nd::kC1OriginW | quest_nd::C1OriginEpoch(epoch);
    std::memcpy(c.bytes.data(), &d, sizeof(d));
  }
  if (timed) {
    l.ww.ns += uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    ++l.ww.timed;
  }
  if (!drop) return false;
  quest_nd::C1wCarryTake(c1w_carry_, c.nd_cmd, lean_frame);
  if (g_p5_wk.note.cmd == &c) g_p5_wk.note.cmd = nullptr;  // (P5-0: the expansion note of a record that goes)
  return true;
}

// ------------------------------------------------------------------------------------------------ O-C1 --
// The record loop, before a draw is recorded (nd_c1_osh_frame_: an alt-3 O-SH sample frame): a marked DIP admitted to
// the open block is recorded with every binding and no vkCmdDraw* (the debug index cap below one primitive).
// Returns the cap to restore, or UINT32_MAX.
uint32_t Gta4NativeGraphicsSystem::NdC1OshBeforeDraw(const NativeCommand& command, size_t command_index) {
  if (!nd_af_sh_ || command.type != CommandType::kDrawIndexedPrimitive ||
      command.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return UINT32_MAX;
  NdAfShState::Oracle& o = nd_af_sh_->o;
  if (o.alt != 3 || o.phase != NdShPhase::kInBlock || o.pending_index != command_index) return UINT32_MAX;
  DrawIndexedPrimitiveCommand d{};
  std::memcpy(&d, command.bytes.data(), sizeof(d));
  if (!(d.origin_flags & quest_nd::kC1OriginMarked)) return UINT32_MAX;
  ++o.c1_marked;
  if (d.origin_flags & quest_nd::kC1OriginNeg) {
    if (o.c1_neg == 1) ++o.c1_neg_inner;
    else if (o.c1_neg == 2) ++o.c1_neg_cross;
    else ++o.c1_neg_other;
  }
  const uint32_t saved = g_quest_debug_draw.index_cap;
  g_quest_debug_draw.index_cap = 1;  // below one primitive of any topology: the draw is not issued
  return saved;
}
// The merge loop: no indexed merge may take a marked draw of an alt-3 sample frame into another draw.
bool Gta4NativeGraphicsSystem::NdC1OshMarked(const NativeCommand& command) const {
  if (command.type != CommandType::kDrawIndexedPrimitive || command.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return false;
  DrawIndexedPrimitiveCommand d{};
  std::memcpy(&d, command.bytes.data(), sizeof(d));
  return (d.origin_flags & quest_nd::kC1OriginMarked) != 0;
}
