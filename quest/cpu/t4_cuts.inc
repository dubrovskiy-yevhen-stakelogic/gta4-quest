// S4 T0 + Y: renderer glue of the title-thread capture cuts. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/p5_side.inc (before lean/lean_stats.inc and lean/lean_builder.inc,
// which call it). Std-only part, counters and the line: quest/cpu/t4_cuts.h; the stream-set table with the node
// arena: quest/lean/live_set_table.h.
//
// gta4_quest_t4 (bits, hot reload, default 0 = byte-identical: one predictable branch on a producer byte per hook,
// a relaxed atomic load where a non-producer thread looks; the one layout change, LiveStreamNode's 16-byte Y4b head
// before `hash`, keeps the span Find reads at its old length):
//   1    Y3a  stream-set nodes in a chunk arena (each arena slot switches at its next Clear: a released frame);
//   2    Y3bc second-stage prefetch of the stream-set node after the material lookup + the next Acquire node;
//   4    Y1   producer_pending_state_ reserved to 4 KB when a swap gave it back less (RecycleInPlace already keeps
//             every capacity: its `kept = {}` never frees -- quest_t4::PendingReserve);
//   16   Y4b  Set* bindings id (BindIdCache: equal ids => equal contents) instead of the 276-byte compare on a set
//             hit, and the set's pin serial / volatile flag copied into the node's head (next to what Find reads);
//   64   T0   counters only (epoch reads / bumps / bumped lines, row repeats, pending regrow and capacities,
//             constant delta regrow, bindings, set hit / miss / rebuild, id RMWs, tids under the capture mutex);
//   256  E1   prefetch of the compact epoch slots (Set* stream / index / texture, the draw's present slots and
//             used stages);
//   2048 E1h  prefetch of the draw's guest buffer headers in QuestLeanCaptureLive (a TranslateVirtual per present
//             slot; slot32's Set*-time PrefetchBufferCapture already fetches them for re-Set buffers: own A/B).
//   (8 Y2, 32 Y7, 128 Y6, 512 E2, 1024 Y9, 4096 Y4a: reserved, not implemented -- section 7.)
// gta4_quest_t4_check N (hot reload; 0 off): every N-th Y4b hit decision and node header read and every N-th Y3
//   commit also take today's path (the 276-byte compare, the set's own fields) and decide by it; must-be-zero:
//   bind_bad (id says equal while the contents differ, or the producer's id does not name its content), hdr_bad,
//   y3_bad (the committed number maps to the node and, when interned, a Find of its key returns it); ep_nolock
//   (T0) always.
// gta4_quest_t4_nc (hot reload; never in fps runs; any bit = check every decision, N = 1): 1 Y1 reserve off (the
//   pend_regrow base again, a sensitivity control: Y1 has no decision to check); 2 a stale bindings id (one per
//   frame until bind_bad > 0); 4 a lying volatile copy, on the safe side (one per frame until hdr_bad > 0); 8 one
//   commit check one node off per window (y3_bad > 0). nc_miss: a requested control (2 / 4 / 8) that was not caught
//   or never injected (its cut bit off, no opportunity): must be 0.
// Latched once per producer frame at the captured Present (T4ProducerPresent, under command_capture_mutex_), so a
// lean frame is all-on or all-off (its stream-set table lives one frame only).
// Line (logcat GTA4CPU, every ~5 s while gta4_quest_t4 is not 0; a change flushes the old window):
//   GTA4CPU t4 w= bits= chk= nc= s= frames= bad= | t0 <per frame> | must ep_nolock bind_bad hdr_bad y3_bad
//     | chk sets bind hdr y3 | nc bind_inj hdr_inj y3_inj rsv_off_frames miss | pool tids tid_over live free slabs
REXCVAR_DEFINE_UINT32(gta4_quest_t4, 2311, "GTA IV/Graphics/Native Renderer",
                      "S4 title capture cuts (bits, exact): 1 stream-set node arena, 2 node prefetch, 4 reserve "
                      "pending_state 4 KB after a swap, 16 bindings id + hot node header, 64 T0 counters, "
                      "256 epoch prefetch, 2048 QLCL buffer header prefetch. GTA4CPU t4 line every 5 s. "
                      "Default 2311 (1|2|4|256|2048)")
    .range(0, 0xFFFF)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_t4_check, 0, "GTA IV/Graphics/Native Renderer",
                      "S4 self-check period N of gta4_quest_t4 (every N-th decision also takes today's path; "
                      "0 off; costs CPU)")
    .range(0, 1u << 20)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_t4_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "S4 negative controls of gta4_quest_t4 (never with fps): 1 no reserve, 2 stale bindings id, "
                      "4 lying node header copy, 8 commit check one node off; any bit checks every decision")
    .range(0, quest_t4::kNcAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(quest_t4::kT0 == kQuestT4SharedT0);

namespace {
// Producer (game render thread, under command_capture_mutex_): the latch, phases, injections and counters
// (quest_t4::State: the host test drives the same protocol functions on its own State).
quest_t4::State g_t4;
uint32_t g_t4_cvar_bits = 0, g_t4_cvar_nc = 0;  // raw cvar values of the latch (change detection)
bool g_t4_bind_reset = false;    // a latch change: the next lean frame drops the producer's bindings id
bool g_t4_pend_shadow = false;   // QuestLeanStateSync mode 1: producer_pending_state_ holds the shadow stream
uint64_t g_t4_frames = 0, g_t4_window_ns = 0, g_t4_serial = 0;
std::array<uint32_t, kVertexStreamCount + 1> g_t4_prev_row{};  // T0 row_rep: the previous draw's slot handles
constexpr uint64_t kT4WindowNs = 5000000000ull;
// Any thread (relaxed): housekeeping bumps, bumps without the capture mutex; taken by the producer at the print.
std::array<std::atomic<uint64_t>, quest_t4::kCount> g_t4_any{};
quest_t4::LineBitmap g_t4_lines;
quest_t4::TidSet g_t4_tids;
thread_local bool t_t4_capture_held = false;  // T0 only: this thread holds command_capture_mutex_

inline void T4AnyAdd(quest_t4::Counter c, uint64_t n = 1) { g_t4_any[c].fetch_add(n, std::memory_order_relaxed); }
inline bool T4AnyT0() { return g_quest_t4_shared.load(std::memory_order_relaxed) & kQuestT4SharedT0; }

// T0: constructed right after command_capture_mutex_ is taken (SubmitTitleCommand, SubmitTextureLock; g_t4 is read
// under it), destroyed with the scope (declared after the lock: before the unlock). T4ProducerPresent enters it when
// T0 is latched on inside the scope, so a Forget*Capture later in the same call is not a false ep_nolock.
struct T4HeldGuard {
  bool entered = false;
  T4HeldGuard() {
    if (g_t4.bits & quest_t4::kT0) [[unlikely]] Enter();
  }
  ~T4HeldGuard() {
    if (entered) [[unlikely]] t_t4_capture_held = false;
  }
  T4HeldGuard(const T4HeldGuard&) = delete;
  T4HeldGuard& operator=(const T4HeldGuard&) = delete;
  [[gnu::noinline]] void Enter() {
    entered = true;
    t_t4_capture_held = true;
    g_t4_tids.Insert(uint32_t(std::hash<std::thread::id>{}(std::this_thread::get_id())) | 1u);
  }
};

// T0 housekeeping sites (texture destroy GS:~23971, buffer reclaim GS:~24161; any thread, count_forgets on).
// `table`: the kind's compact epoch table (QuestLeanCompactEpochTable): the slot's real cache line is marked.
template <typename Table>
void T4NoteHousekeepingBump(const Table& table, uint32_t handle, bool buffer) {
  if (!T4AnyT0()) [[likely]] return;
  T4AnyAdd(buffer ? quest_t4::kEpBfB : quest_t4::kEpBfT);
  g_t4_lines.Mark(quest_t4::EpochLine(buffer, reinterpret_cast<uintptr_t>(table.SlotAddress(handle)),
                                      reinterpret_cast<uintptr_t>(table.slots.data())));
}

// T0: producer_pending_state_ appends (CoalesceStateCommand, the lean state sync's registrations). Not counted while
// the vector is the mode-1 shadow stream (QuestLeanStateSync swaps it in).
inline void T4AppendPending(std::vector<uint8_t>& out, const uint8_t* data, size_t size) {
  if (!(g_t4.bits & quest_t4::kT0)) [[likely]] {
    AppendBytes(out, data, size);
    return;
  }
  const size_t capacity = out.capacity();
  AppendBytes(out, data, size);
  if (out.capacity() != capacity && !g_t4_pend_shadow) ++g_t4.p[quest_t4::kPendRegrow];
}
// After producer_pending_state_ was swapped with a (recycled) command's vector, g_t4.bits != 0. T0: the capacity it
// got back (pend_in_*); Y1: reserve kReservePending when that is less.
inline void T4AfterPendingSwap(std::vector<uint8_t>& pending) {
  if (g_t4.bits & quest_t4::kT0) ++g_t4.p[quest_t4::kPendIn1k + quest_t4::PendBucket(pending.capacity())];
  if (const size_t reserve = quest_t4::PendingReserve(g_t4.bits, g_t4.nc, pending.capacity())) {
    pending.reserve(reserve);
    if (g_t4.bits & quest_t4::kT0) ++g_t4.p[quest_t4::kPendReserve];
  }
}

// Producer: the window.
void T4WindowStart() {
  g_t4.p = {};
  g_t4_frames = 0;
  g_t4_window_ns = QcpuNowNs();
  for (auto& counter : g_t4_any) counter.store(0, std::memory_order_relaxed);
  (void)g_t4_lines.Take();
  g_t4_tids.Reset();
  g_t4.nc_bind_left = (g_t4.nc & quest_t4::kNcBind) ? 1u : 0u;
  g_t4.nc_hdr_left = (g_t4.nc & quest_t4::kNcHdr) ? 1u : 0u;
  g_t4.nc_y3_left = (g_t4.nc & quest_t4::kNcY3) ? 1u : 0u;
}
template <typename PoolStats>
void T4Print(const PoolStats& pool) {
  using namespace quest_t4;
  Counts c = g_t4.p;
  for (uint32_t i = 0; i < kCount; ++i) c[i] += g_t4_any[i].load(std::memory_order_relaxed);
  c[kTids] = g_t4_tids.Count();
  c[kTidOverflow] = g_t4_tids.Overflow();
  c[kPoolLive] = pool.live;
  c[kPoolFree] = pool.free;
  c[kPoolSlabs] = pool.slabs;
  QcpuLogLines({FormatLine(++g_t4_serial, g_t4.bits, g_t4.check, g_t4.nc,
                           double(QcpuNowNs() - g_t4_window_ns) / 1e9, g_t4_frames, c)});
}

// The captured Present (producer, every frame, after UcpProducerPresent and before QuestLeanBeginProducerFrame):
// latch the bits for the next producer frame, publish what other threads read, the 5 s line. `held`: this
// SubmitTitleCommand's guard (entered here when T0 comes on). `pool` returns the command pool's statistics (called
// only for a line).
template <typename PoolFn>
void T4ProducerPresent(T4HeldGuard& held, PoolFn&& pool) {
  const uint32_t cvar_bits = REXCVAR_GET(gta4_quest_t4);
  const uint32_t check = REXCVAR_GET(gta4_quest_t4_check);
  const uint32_t cvar_nc = REXCVAR_GET(gta4_quest_t4_nc);
  if (cvar_bits != g_t4_cvar_bits || check != g_t4.check || cvar_nc != g_t4_cvar_nc) [[unlikely]] {
    if (g_t4.bits && g_t4_frames) T4Print(pool());  // flush the old window
    g_t4_cvar_bits = cvar_bits;
    g_t4_cvar_nc = cvar_nc;
    g_t4.bits = cvar_bits & quest_t4::kImplemented;
    g_t4.check = check;
    g_t4.nc = g_t4.bits ? cvar_nc & quest_t4::kNcAll : 0u;
    g_t4.force_check = g_t4.nc != 0;
    g_t4_bind_reset = true;
    g_t4.set_phase = g_t4.hdr_phase = g_t4.commit_phase = 0;
    g_t4_prev_row = {};
    g_quest_t4_shared.store(g_t4.bits, std::memory_order_relaxed);
    if ((g_t4.bits & quest_t4::kT0) && !held.entered) held.Enter();
    T4WindowStart();
    return;
  }
  if (!g_t4.bits) [[likely]] return;
  ++g_t4_frames;
  if (g_t4.bits & quest_t4::kT0) g_t4.p[quest_t4::kEpLines] += g_t4_lines.Take();
  if (g_t4.nc & quest_t4::kNcReserve) ++g_t4.p[quest_t4::kNcReserveFrames];
  // The Y4b injections need a later lookup of the same frame to be seen: one more per frame until caught.
  if ((g_t4.nc & quest_t4::kNcBind) && !g_t4.p[quest_t4::kBindBad]) g_t4.nc_bind_left = 1;
  if ((g_t4.nc & quest_t4::kNcHdr) && !g_t4.p[quest_t4::kHdrBad]) g_t4.nc_hdr_left = 1;
  if (QcpuNowNs() - g_t4_window_ns < kT4WindowNs) return;
  T4Print(pool());
  T4WindowStart();
}

// ---- Lean builder hooks (QuestLeanCaptureLive / QuestLeanBeginProducerFrame; producer). The protocol itself is
// quest_t4::OnBindingsChanged / BindingsDiffer / NodeHeader / OnSetCommitted (t4_cuts.h, driven by the host test).

// The Set* bindings content changed (the streams_rev branch, after view_bindings / view_bindings_hash moved), with
// g_t4.bits != 0. Y4b: the content's id. With the bits 0 view_bind_id stays 0: only this sets it, and a latch change
// zeroes it in QuestLeanBeginProducerFrame before any draw of the new latch.
template <typename Producer>
void T4OnBindingsChanged(Producer& producer) {
  quest_t4::OnBindingsChanged(g_t4, producer);
}
// A stream-set lookup (the Find result, null on a miss), with g_t4.bits != 0: "differ" (quest_t4::BindingsDiffer).
template <typename Node, typename Producer>
bool T4BindingsDiffer(const Node* node, const Producer& producer) {
  return quest_t4::BindingsDiffer(g_t4, node, producer);
}
// A set hit's pin serial / volatile flag, Y4b on.
template <typename Node>
void T4NodeHeader(const Node& node, uint64_t& pin_serial, bool& volatile_set) {
  quest_t4::NodeHeader(g_t4, node, pin_serial, volatile_set);
}
// A stream set was committed (miss path, after Commit; `interned`: Commit's result), with g_t4.bits != 0.
template <typename Table, typename Node>
void T4OnSetCommitted(Table& table, Node& node, bool interned) {
  quest_t4::OnSetCommitted(g_t4, table, node, interned);
}

// T0: the draw's stream / IB row (row_slots, row_rep).
template <size_t N>
void T4NoteRow(const std::array<uint32_t, N>& handles, uint32_t present_mask) {
  static_assert(N == kVertexStreamCount + 1);
  for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
    const uint32_t slot = uint32_t(std::countr_zero(mask));
    ++g_t4.p[quest_t4::kRowSlots];
    if (handles[slot] == g_t4_prev_row[slot]) ++g_t4.p[quest_t4::kRowRep];
  }
  g_t4_prev_row = handles;
  g_t4.p[quest_t4::kEpRdB] += uint32_t(std::popcount(present_mask));
}
inline void T4Count(quest_t4::Counter c, uint64_t n = 1) {
  if (g_t4.bits & quest_t4::kT0) [[unlikely]] g_t4.p[c] += n;
}
}  // namespace

// T0: a Forget*Capture bump (count_forgets on; GSH ForgetBufferCapture / ForgetTextureCapture, any caller).
void Gta4NativeGraphicsSystem::QuestT4NoteForget(uint32_t handle, bool buffer) {
  (void)handle;
  const quest_t4::Counter counter = buffer ? quest_t4::kEpBpB : quest_t4::kEpBpT;
  if (t_t4_capture_held) {
    ++g_t4.p[counter];  // serialized with the producer by command_capture_mutex_
    return;
  }
  T4AnyAdd(quest_t4::kEpNoLock);
  T4AnyAdd(counter);
}
