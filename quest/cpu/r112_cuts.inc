// Renderer glue of the second round of CPU cuts (title + recorder). Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/r11_cuts.inc. Std-only parts: quest/cpu/r112_cuts.h (host test
// quest/cpu/tests/r112_cuts_tests.cpp).
//
// gta4_quest_r112 (hot reload; 0 = every path as before). Latches: the recorder's bits once per recorded
// frame (R112Latch, from R11Latch's caller), the title thread's at every captured Present
// (R112TitleLatch), the stereo layer's through quest_stereo::SetR112Flags, the lean-state library's
// through quest_lean::StateSetTlsFree (title latch). The worker reads g_r112_any (relaxed).
//    1  R2  shader file-name classes: NativeShader::quest_nd_name_class (set once at RegisterShader from
//           the immutable file name) answers NdIsPs41's file-name test and the "deferred_lighting" short-
//           name test (NdIsLightingShader: NdClassifyDraw, the E9 probe) without string scans.
//    2  R5  prefetch v2: RecordNativeFrame fetches every line of the command's hot head (type ..
//           vertex_buffers), nd_cmd and the constant-hash line 4 commands ahead, 4 lines of the pipeline
//           state 2 ahead and the VS / PS / IB objects 1 ahead; the A-full look-ahead fetches its next
//           commands' lines 4 ahead. Prefetch only (no state change).
//    4  R3  stereo W-hooks (stereo_tape.cpp): the rec_global Rec() path (no t_rec TLS), the recorder
//           thread's eye-push state in an owner-tagged global (no t_eye TLS; handed over to / from t_eye at
//           BeginFrame / EndFrame), one Rec() per hook, blob / FCmd appends without the zero-fill.
//    8  R1  A-full run facts: the render worker, which computes NdFactsOf(command, false) for every draw
//           already (lite bit 128), also takes the run-key hashes and keeps the facts in the command
//           (nd_facts_box, stamped with its dyn_m0 latch); the recorder's NdAfRecorderFacts takes them
//           when the stamp matches its own latch, recomputing only `page` (descriptor_page / copy are
//           written by PrepareFrameTextures on the recorder after the worker) and `isolated` (temporal_scene_binding is written by PrepareTemporalFrame on the recorder too).
//   16  T1  compact stream sets (lean_builder.inc): a stream-set miss writes the resource part of the
//           present slots only (the Set* part is read from the node's packed bindings by
//           QuestLeanStreamAt), and skips the inline-buffer attempt (0 hits per frame: sets are per frame,
//           so every buffer's first use of a frame validates through CaptureBufferResource, which answers
//           exactly what the inline path answered).
//   32  T2  stream-set miss: the capture state of every present buffer prefetched in two stages before
//           the capture loop (way + pin -> pinned resource -> guest bytes and shadow payload of this
//           capture's validation range).
//   64  T3  worker wake gating: SubmitTitleCommand / QuestLeanEmitFlushCarrier notify only while the
//           worker sleeps in its wait (render_worker_sleeping_, written in the wait predicate, read
//           under render_mutex_ right after the push).
//  128  T5  lean-state hooks: the owner identity is the thread pointer (no t_token TLS) and the noted
//           command is read only when one is outstanding (no t_noted TLS) -- lean_state_shared.cpp.
//  256      ndtile::Probe (gta4_quest_nd_tile_properties, the measurement launch's args only): a shape
//           seen with the same views returns before g_mutex and the description strings.
// gta4_quest_r112_check (hot reload; the same bits; costs CPU, never with fps):
//    1  every class answer recomputed by the string path -> nc_bad (the string answer is used)
//    4  every slim Rec() / eye-state decision compared with the TLS path -> hk_bad (TLS answer used)
//    8  every taken copy compared field by field with a recorder recomputation -> fx_bad (recomputation
//       used); the stamp keeps a dyn_m0 change between worker and recorder a miss (fx_miss); negative
//       control: a one-word mutation of the copy must compare different, else fx_bad
//    4  also every reused Rec() / Taping() answer of a hook against a fresh one -> hk_bad
//   16  every 8th compact set also written in full into a scratch set and compared through the readers'
//       accessor -> set_bad; the lean O1 oracle (gta4_quest_lean_audit, default 8) compares the
//       expansion of audited records with the old capture in any case
//   64  every skipped wake: the queue must be non-empty under the lock -> wake_bad (true by construction);
//       the worker waits in 250 ms slices, a slice that times out on a non-empty queue (a lost wake) ->
//       wake_bad as well (R112WorkerWait)
//  128  every TLS-free identity / noted read compared with the TLS answer -> tl_bad (on a difference
//       "not the owner" is used, the safe side)
//  256  every fast answer runs the old probe key too; it must be in `seen` -> tp_bad
// Line "GTA4CPU r112 frames=300 bits= check= <counters> check_verdict=" every 300 recorded frames while
// either cvar is non-zero (quest_r112::FormatLine).
REXCVAR_DEFINE_UINT32(gta4_quest_r112, 511, "GTA IV/Graphics/Native Renderer",
                      "R11 title / recorder CPU cuts (bits): 1 shader name classes, 2 recorder prefetch v2, "
                      "4 stereo hook slimming, 8 A-full facts from the worker, 16 compact stream sets, 32 capture "
                      "prefetch on a set miss, 64 worker wake gating, 128 lean-state hooks without TLS, 256 "
                      "tile-probe early-out (measurement args).")
    .range(0, 511)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_r112_check, 0, "GTA IV/Graphics/Native Renderer",
                      "R11 self-checks of the gta4_quest_r112 bits (same bits; costs CPU): 1 name classes vs "
                      "the strings, 4 slim hooks vs TLS, 8 worker facts vs recomputation, 16 compact sets vs a full "
                      "write, 64 skipped wakes, 128 TLS-free identity, 256 tile-probe fast answers")
    .range(0, 511)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
uint32_t g_r112 = 0;        // recorder latch (R112Latch, every recorded frame)
uint32_t g_r112_check = 0;  // recorder latch
uint32_t g_r112_title = 0;        // title latch (R112TitleLatch, every captured Present; title thread only)
uint32_t g_r112_title_check = 0;  // title latch
uint32_t g_r112_sent = UINT32_MAX;        // the (bits, check) last given to the stereo layer
uint32_t g_r112_title_sent = UINT32_MAX;  // ... to the lean-state library
std::atomic<uint32_t> g_r112_any{0};  // bits | check << 9, for the render worker (relaxed)
quest_r112::Total g_r112_totals[quest_r112::kCount];
uint64_t g_r112_frames = 0;                    // recorder: frames of the open window
uint64_t g_r112_start[quest_r112::kCount] = {};  // totals at the window start
uint32_t g_r112_set_check_phase = 0;  // title: every 8th compact set checked
// Check 64 on the worker: waits that timed out with the queue non-empty (a lost wake).
std::atomic<uint64_t> g_r112_wake_stalls{0};

inline void R112Count(quest_r112::Counter c, uint64_t n = 1) { g_r112_totals[c].Add(n); }
inline void R112Now(uint64_t* out) {
  for (uint32_t i = 0; i < quest_r112::kCount; ++i) out[i] = g_r112_totals[i].Get();
#if REX_PLATFORM_ANDROID
  // The stereo layer's and the lean-state library's own totals (their counters only).
  uint64_t stereo[quest_r112::kCount] = {};
  quest_stereo::R112Totals(stereo);
  for (const uint32_t c : {quest_r112::kHkChecked, quest_r112::kHkBad, quest_r112::kTpFast, quest_r112::kTpChecked,
                           quest_r112::kTpBad})
    out[c] = stereo[c];
#endif
  // Check 64's worker side (a wait that timed out on a non-empty queue) counts as wake_bad too.
  out[quest_r112::kWakeBad] += g_r112_wake_stalls.load(std::memory_order_relaxed);
  uint64_t tl_checked = 0, tl_bad = 0;
  quest_lean::StateTlsTotals(&tl_checked, &tl_bad);
  out[quest_r112::kTlChecked] = tl_checked;
  out[quest_r112::kTlBad] = tl_bad;
}
// FrameRecorderMain, every frame (QcpuRecFrameBegin, after R11Latch).
void R112Latch() {
  const uint32_t bits = REXCVAR_GET(gta4_quest_r112) & quest_r112::kAllBits;
  const uint32_t check = REXCVAR_GET(gta4_quest_r112_check) & quest_r112::kAllBits;
  if (bits != g_r112 || check != g_r112_check) [[unlikely]] {
    g_r112_frames = 0;  // a new window on any change
    R112Now(g_r112_start);
  }
  g_r112 = bits;
  g_r112_check = check;
  const uint32_t sent = bits | (check << 9);
  if (sent != g_r112_sent) [[unlikely]] {
#if REX_PLATFORM_ANDROID
    quest_stereo::SetR112Flags(bits & quest_r112::kStereoBits, check & quest_r112::kStereoBits);
#endif
    g_r112_any.store(sent, std::memory_order_relaxed);
    g_r112_sent = sent;
  }
}
// FrameRecorderMain, end of the iteration (QcpuRecFrameEnd, after R11EndFrame).
void R112EndFrame() {
  if (!(g_r112 | g_r112_check)) [[likely]] return;
  if (++g_r112_frames < kQcpuLogFrames) return;
  uint64_t now[quest_r112::kCount];
  R112Now(now);
  QcpuLogLines({quest_r112::FormatLine(g_r112_frames, g_r112, g_r112_check, now, g_r112_start)});
  g_r112_frames = 0;
  std::memcpy(g_r112_start, now, sizeof(now));
}
// SubmitTitleCommand, every captured Present (title thread, command_capture_mutex_ held).
void R112TitleLatch() {
  g_r112_title = REXCVAR_GET(gta4_quest_r112) & quest_r112::kTitleBits;
  g_r112_title_check = REXCVAR_GET(gta4_quest_r112_check) & quest_r112::kTitleBits;
  const uint32_t sent = (g_r112_title & quest_r112::kTitleNoTls) | ((g_r112_title_check & quest_r112::kTitleNoTls) << 9);
  if (sent != g_r112_title_sent) [[unlikely]] {
    // The owner thread (it submits the Present), outside any of its hooks: the library translates the
    // stored owner identity to the new form (no ownership move is seen).
    quest_lean::StateSetTlsFree((g_r112_title & quest_r112::kTitleNoTls) != 0,
                                (g_r112_title_check & quest_r112::kTitleNoTls) != 0);
    g_r112_title_sent = sent;
  }
}
// Check 1 (R2): the class answer against the string path's; the string answer is returned.
inline bool R112CheckName(bool fast, bool slow) {
  R112Count(quest_r112::kNcChecked);
  if (fast != slow) R112Count(quest_r112::kNcBad);
  return slow;
}
}  // namespace

// R2's helpers (NdIsLightingShader, the class test of NdIsPs41) are in quest/deferred/nd_common.inc beside
// NdShortName, the string path they keep for bit 1 off.

// T3 (bit 64; title latch): the producer's wake after a publish, under render_mutex_ (`sleeping` =
// render_worker_sleeping_, `queue` = render_queue_ with this publish in it). Check 64 (title side): a
// skipped wake must leave a non-empty queue -> wake_bad. (that holds by construction -- the push precedes
// it -- so it cannot catch the real failure, a worker blocked while the flag says it is not;
// R112WorkerWait below is the check that can.)
template <typename Queue>
bool R112GateWake(bool wake, bool sleeping, const Queue& queue) {
  if (!wake) return false;
  R112Count(quest_r112::kWakeOld);
  if (quest_r112::GatedWake(wake, true, sleeping)) return true;
  R112Count(quest_r112::kWakeSkipped);
  if (g_r112_title_check & quest_r112::kWakeGate) [[unlikely]] {
    R112Count(quest_r112::kWakeChecked);
    if (queue.empty()) R112Count(quest_r112::kWakeBad);
  }
  return false;
}

// T3 check (bit 64 and check bit 64, g_r112_any): the render worker's wait on render_condition_ in slices
// of 250 ms; a slice that times out and finds the queue non-empty is a wake that never came (the failure
// the gate could cause; also the pre-existing notify_one-to-a-producer case) -> g_r112_wake_stalls
// (wake_bad), and the worker goes on (the check heals the stall it reports). Gameplay never leaves the
// worker idle for 250 ms with work queued, so a count is a lost wake, not noise. Off: the plain wait as
// before.
template <typename Lock, typename Cv, typename Pred, typename Queue>
void R112WorkerWait(Lock& lock, Cv& cv, Pred pred, const Queue& queue) {
  const uint32_t any = g_r112_any.load(std::memory_order_relaxed);
  if (!(any & (any >> 9) & quest_r112::kWakeGate)) [[likely]] {
    cv.wait(lock, pred);
    return;
  }
  while (!pred()) {
    if (cv.wait_for(lock, std::chrono::milliseconds(250)) == std::cv_status::timeout && !queue.empty())
      g_r112_wake_stalls.fetch_add(1, std::memory_order_relaxed);
  }
}

// R5 (bit 2; recorder latch): the prefetch v2 of RecordNativeFrame and the A-full look-ahead. Templates
// (NativeCommand is a private member type). Prefetch only: PRFM never faults, nothing is written.
// 4 ahead: every line of the command's hot head (type .. vertex_buffers: the fields every walk and the
// merge scans read), the constant-hash line, quest_draw_key / nd_cmd and the R1 facts box (A-full).
template <typename Command>
void R112PrefetchCommand(const Command& c) {
  const auto* const begin = reinterpret_cast<const uint8_t*>(&c.type);
  const auto* const end = reinterpret_cast<const uint8_t*>(&c.vertex_buffers) + sizeof(c.vertex_buffers);
  for (const uint8_t* p = begin; p < end; p += 64) __builtin_prefetch(p);
  __builtin_prefetch(end - 1);
  __builtin_prefetch(&c.captured_vertex_constants_hash);
  __builtin_prefetch(&c.quest_draw_key);
  __builtin_prefetch(&c.nd_cmd);
  // R1's box (bit 8 reads all of it for a draw; the stamp's line alone left two lines out).
  for (size_t offset = 0; offset < sizeof(c.nd_facts_box); offset += 64) __builtin_prefetch(c.nd_facts_box + offset);
  __builtin_prefetch(&c.nd_facts_stamp);
}
// 2 ahead (the command's pointers are in cache by then): 4 lines of the pipeline state, the shader state.
template <typename Command>
void R112PrefetchState(const Command& c) {
  if (const auto* state = c.pipeline_state.get()) {
    const auto* const p = reinterpret_cast<const uint8_t*>(state);
    for (uint32_t line = 0; line < 4; ++line) __builtin_prefetch(p + line * 64);
  }
  if (const auto* state = c.shader_state.get()) __builtin_prefetch(state);
}
// 1 ahead (the state lines are in cache by then): the VS / PS objects (head and the nd_* read masks the
// run facts read) and the index buffer resource.
template <typename Command>
void R112PrefetchObjects(const Command& c) {
  if (const auto* state = c.pipeline_state.get()) {
    for (const auto* shader : {state->vertex_shader_resource, state->pixel_shader_resource}) {
      if (!shader) continue;
      __builtin_prefetch(shader);
      __builtin_prefetch(&shader->nd_read_groups);
    }
  }
  if (const auto* ib = c.index_buffer.get()) __builtin_prefetch(ib);
}
