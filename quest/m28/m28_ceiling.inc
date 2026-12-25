// CPU ceiling arms, renderer side (pure logic quest/m28/m28_ceiling.h, host test
// quest/m28/tests/run_m28_ceiling_tests.sh).
// Included by graphics_system.cpp inside rex::graphics::gta4_native right after m28/m28_cpu.inc (before
// lean/lean_builder.inc, whose flush carrier times its backpressure wait here). MEASUREMENT ONLY.
//
// (1) gta4_quest_m28_title_shskip (hot, default 0). The title side (gta4-recomp/src/gta4_native_hooks.cpp, reads this
//     cvar through the registry every 8 presents) predicts the hold of the next frame at each Present from the
//     environment of the frame that ends (one frame old: inexact by design) and, on a predicted hold, does not capture
//     the frame's shadow-map draws nor the clears / resolves of the shadow window (the recorder's own drop rule,
//     mirrored on the guest device state). The Present of that frame carries kQuestSourceSkipM28ShadowHold. Here the
//     recorder (RecordNativeFrame, block) takes the title's decision as the frame's decision (the draws are gone),
//     evaluates its own rule anyway and counts the disagreements; the state follows the frames that really redraw. The
//     tag bit is honoured even with the cvar 0 (the title latches the cvar every 8 presents).
//     Line (GTA4CPU, every 150 frames): m28-shskip w= cvar= frames= title_hold= evaluated= real_hold= agree= stale=
//       extra= noeval= noeval_hold= night_hold= leak_draws/hold_f= shadow_draws/redraw_f=
//       seeded= seed_miss= tail_frames= sb_rec/hold_f= r1_rec/hold_f= r1_copy/f=
//     SH1: the base stream of a held frame still has the window and R0 (dropped by the recorder), and SH1 T5(b) / the
//     bit-2 swap trust key on them (NdShtAtSb runs only after a seen R0). The arm removes them on the title, so after
//     NdShtFrameBegin a held frame's SH1 frame arms a seed (NdShtArmHeldSeed, quest/deferred/nd_sh_tail.inc): the first
//     draw with SB's signature (the remembered 13 sampled into the remembered c14) finds the window and R0 seen and
//     dropped right before it, so SB and R1 meet the same rules as in base (without the seed they were recorded on
//     every held frame and broke the c14_first trust: bit 2 never planned).
//     Flush presents of a texture lock (device 0, no tag) are not arm frames (not counted, the recorder's own rule).
//     Not removed by the arm: the guest CPU that generates the pass. (T-hold slice 1 correction: with the default
//     gta4_quest_lean_state=2 the window's Set* are only noted and synced at the next capture, so the arm already
//     removed them -- lean-state emitted 8549 -> 6530 slots; `sets/hold_f = 0` is the coalesce early exit the lean
//     state bypasses, and the pending bytes now also count the lean flush carrier, which carries most spans.) Line (GTA4CPU, producer, every 150 arm
//     presents): m28-shskip-pend w= hold_f= redraw_f= sets/hold_f= sets/redraw_f= pend_kb/hold_f= pend_kb/redraw_f=
//     Breaks: the map follows a schedule decided on a one-frame-old camera (stale = a redraw the recorder wanted and
//     did not get); a shadow draw that reaches the recorder on a held frame anyway (cached-list replay) is dropped
//     there as today (leak_draws).
// (2) gta4_quest_m28_nodrain (hot, default 0; bits). The recorder cannot skip the GtaVkPlay drain safely: the drain is
//     what makes the command buffer complete before vkEndCommandBuffer / vkQueueSubmit, and both run inside the
//     presenter's RefreshGuestOutput callback (the guest-output image access semaphores, MarkImageAccessSubmitted and
//     the completion object belong to that callback; vulkan_presenter.cpp is out of scope). The closest safe arm:
//       1  early release: the title's present slot (queued_title_presents_) is released when the recorder ENTERS the
//          drain wait instead of after the submit and PublishFrame (FinishPresent then skips its decrement): the
//          title / lean producer blocked on gta4_native_max_queued_frames resumes drain + submit earlier. Breaks the
//          "max_queued presents" bound by that interval (one more frame may be captured ahead, ~4 ms).
//       2  drain telemetry only: the recorder's wall in quest_stereo::EndFrame per title frame (histogram; flush
//          presents of a texture lock are not counted).
//     What bit 1 measures: a partial gta4_native_max_queued_frames = 3 for the drain + submit interval, i.e. the depth
//     of the present queue as seen by the title, NOT the recorder freed from the drain (the M1 gain).
//     Read it only against the control arm --gta4_native_max_queued_frames=3 and only when base shows the title
//     blocked on presents (m28-bp why_presents > 0).
//     Line (GTA4CPU, every 150 frames): m28-nodrain w= bits= frames= early= unblocked= lead_ms/early= drain_ms/f=
//       drain_p50= drain_p90= drain_p99= drain_max=
// (3) gta4_quest_m28_bp (hot, default 0; latched at the producer's Present): while on, the producer's capacity waits
//     are timed when they block (the bool the wait computes anyway decides whether the two clock reads run). Sites:
//     the lean flush carrier (lean_builder.inc), SubmitTitleCommand, the texture lock's queue wait; plus the title's
//     wait for the synchronous texture lock to execute on the worker (lock_sync, two clock reads per lock while on).
//     Off: one relaxed bool per blocking wait / texture lock, one cvar read per producer Present, no line.
//     Line (GTA4CPU, every 150 producer presents): m28-bp w= frames= bp_ms/f= waits/f= max_ms= lean_ms/f= submit_ms/f=
//       lock_ms/f= why_queue= why_presents= lock_sync_ms/f= lock_syncs/f= blocked_ms/f=
REXCVAR_DEFINE_UINT32(gta4_quest_m28_title_shskip, 0, "GTA IV/Graphics/Native Renderer",
                      "CPU ceiling arm (measurement only): 1 = the title predicts the shadow hold from the "
                      "previous frame and does not capture the shadow-map draws / window clears / resolves of held "
                      "frames; the recorder follows the title's decision and logs disagreements "
                      "(GTA4CPU m28-shskip)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m28_nodrain, 0, "GTA IV/Graphics/Native Renderer",
                      "CPU ceiling arm (measurement only), bits: 1 release the title's present slot when the "
                      "recorder enters the GtaVkPlay drain (not after the submit); 2 log the per-frame drain wait. "
                      "GTA4CPU m28-nodrain.")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m28_bp, 0, "GTA IV/Graphics/Native Renderer",
                      "M0 (measurement only): 1 = time the title's backpressure waits (lean flush "
                      "carrier, SubmitTitleCommand, texture lock) and its synchronous texture-lock waits; GTA4CPU "
                      "m28-bp every 150 presents.")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// ---- (3) backpressure: producer threads (relaxed atomics: the texture lock may come from another thread) ----
std::atomic<bool> g_m28_bp_on{false};  // latched at the producer's Present (gta4_quest_m28_bp)
std::array<std::atomic<uint64_t>, quest_m28c::kBpSites> g_m28_bp_ns{}, g_m28_bp_waits{};
std::atomic<uint64_t> g_m28_bp_max_ns{0}, g_m28_bp_why_queue{0}, g_m28_bp_why_presents{0};
uint64_t g_m28_bp_frames = 0, g_m28_bp_window = 0;  // the captured Present (command_capture_mutex_)

inline bool M28BpOn() { return g_m28_bp_on.load(std::memory_order_relaxed); }
// At the wait's entry, only when it will block and the knob is on (`why` != 0).
inline uint32_t M28BpWhy(bool queue_full, bool presents_full) {
  if (!M28BpOn()) [[likely]] return 0;
  return (queue_full ? quest_m28c::kBpWhyQueue : 0u) | (presents_full ? quest_m28c::kBpWhyPresents : 0u);
}
void M28BpEnd(uint64_t t0, quest_m28c::BpSite site, uint32_t why) {
  const uint64_t now = QcpuNowNs();
  const uint64_t ns = now > t0 ? now - t0 : 0;
  g_m28_bp_ns[site].fetch_add(ns, std::memory_order_relaxed);
  g_m28_bp_waits[site].fetch_add(1, std::memory_order_relaxed);
  if (why & quest_m28c::kBpWhyQueue) g_m28_bp_why_queue.fetch_add(1, std::memory_order_relaxed);
  if (why & quest_m28c::kBpWhyPresents) g_m28_bp_why_presents.fetch_add(1, std::memory_order_relaxed);
  if (site == quest_m28c::kBpLockSync) return;  // (max_ms: the capacity waits)
  uint64_t max = g_m28_bp_max_ns.load(std::memory_order_relaxed);
  while (ns > max && !g_m28_bp_max_ns.compare_exchange_weak(max, ns, std::memory_order_relaxed)) {
  }
}
void M28BpReset() {
  for (uint32_t s = 0; s < quest_m28c::kBpSites; ++s) {
    g_m28_bp_ns[s].store(0, std::memory_order_relaxed);
    g_m28_bp_waits[s].store(0, std::memory_order_relaxed);
  }
  g_m28_bp_why_queue.store(0, std::memory_order_relaxed);
  g_m28_bp_why_presents.store(0, std::memory_order_relaxed);
  g_m28_bp_max_ns.store(0, std::memory_order_relaxed);
  g_m28_bp_frames = 0;
}
// The captured Present (SubmitTitleCommand, next to M28ProducerPresent): the latch; while on one increment and a line
// every 150 frames. Off: one cvar read.
void M28BpProducerPresent() {
  const bool on = REXCVAR_GET(gta4_quest_m28_bp) != 0;
  if (on != M28BpOn()) [[unlikely]] {
    M28BpReset();  // (a window never mixes on and off frames; waits in flight at the switch may land in either)
    g_m28_bp_on.store(on, std::memory_order_relaxed);
  }
  if (!on) [[likely]] return;
  if (++g_m28_bp_frames < quest_m28c::kLineFrames) [[likely]] return;
  quest_m28c::Bp b;
  for (uint32_t s = 0; s < quest_m28c::kBpSites; ++s) {
    b.ns[s] = g_m28_bp_ns[s].exchange(0, std::memory_order_relaxed);
    b.waits[s] = g_m28_bp_waits[s].exchange(0, std::memory_order_relaxed);
  }
  b.why_queue = g_m28_bp_why_queue.exchange(0, std::memory_order_relaxed);
  b.why_presents = g_m28_bp_why_presents.exchange(0, std::memory_order_relaxed);
  b.max_ns = g_m28_bp_max_ns.exchange(0, std::memory_order_relaxed);
  QcpuLogLines({quest_m28c::BpLine(++g_m28_bp_window, g_m28_bp_frames, b)});
  g_m28_bp_frames = 0;
}

// ---- (1) title shadow skip, producer side: the Set* the arm leaves (command_capture_mutex_) ----
struct M28PendState {
  bool on = false;  // latched at the producer's Present (gta4_quest_m28_title_shskip != 0)
  uint64_t frame_sets = 0, frame_bytes = 0;
  uint64_t frames = 0, window = 0;
  quest_m28c::ShskipPend stats;
};
M28PendState g_m28_pend;
// A Set* absorbed by CoalesceStateCommand / pending bytes handed to a captured command (off: one bool test each).
inline void M28PendNoteSet() {
  if (g_m28_pend.on) [[unlikely]] ++g_m28_pend.frame_sets;
}
inline void M28PendNoteSwap(size_t bytes) {
  if (g_m28_pend.on) [[unlikely]] g_m28_pend.frame_bytes += bytes;
}
// The captured Present (before its own pending swap): the frame it ends, by its tag. Off: one cvar read.
void M28PendProducerPresent(const uint8_t* present_bytes, size_t size) {
  auto& s = g_m28_pend;
  const bool on = REXCVAR_GET(gta4_quest_m28_title_shskip) != 0;
  if (!on && !s.on) [[likely]] return;
  if (on != s.on) {  // (the first frame after a switch is partial: not counted)
    const uint64_t window = s.window;
    s = M28PendState{};
    s.on = on;
    s.window = window;
    return;
  }
  PresentCommand present{};
  if (size >= sizeof(present)) std::memcpy(&present, present_bytes, sizeof(present));
  const size_t k = (present.quest_source_skip & kQuestSourceSkipM28ShadowHold) ? 1 : 0;
  ++s.stats.frames[k];
  s.stats.sets[k] += s.frame_sets;
  s.stats.bytes[k] += s.frame_bytes;
  s.frame_sets = s.frame_bytes = 0;
  if (++s.frames >= quest_m28c::kLineFrames) {
    QcpuLogLines({quest_m28c::ShskipPendLine(++s.window, s.stats)});
    s.stats = {};
    s.frames = 0;
  }
}

// ---- (1) title shadow skip, recorder side (recorder thread: plain statics) ----
struct M28ShskipRecState {
  bool frame_on = false;    // this frame is an arm frame (NdShtEndFrame reports its tail)
  bool title_hold = false;  // this frame's tag
  bool evaluated = false;   // the rule ran its day branch this frame
  uint32_t cvar = 0;
  uint64_t window = 0;
  quest_m28c::ShskipRec stats;
};
M28ShskipRecState g_m28_shskip_rec;

// RecordNativeFrame, before the block. Off: one cvar read, one bit test, one store. A flush present of a texture
// lock (device 0: a partial frame, never tagged) is not an arm frame: the recorder's own rule, not counted.
inline bool M28ShskipFrameBegin(uint32_t source_skip_tag, bool title_present) {
  const uint32_t cvar = REXCVAR_GET(gta4_quest_m28_title_shskip);
  const bool tagged = (source_skip_tag & kQuestSourceSkipM28ShadowHold) != 0;
  auto& s = g_m28_shskip_rec;
  if ((!cvar && !tagged) || !title_present) [[likely]] {
    s.frame_on = false;
    return false;
  }
  s.frame_on = true;
  s.cvar = cvar;
  s.title_hold = tagged;
  s.evaluated = false;
  ++s.stats.frames;
  if (tagged) ++s.stats.title_hold;
  return true;
}
// T-hold: a part that executes a T-hold record is not an arm frame (its tag bit 3 is T-hold's).
inline bool M28ShskipFrameOff() {
  g_m28_shskip_rec.frame_on = false;
  return false;
}
// The day branch of the rule: the recorder's own verdict -> the effective one (the title's).
inline bool M28ShskipDecide(bool real_redraw) {
  auto& s = g_m28_shskip_rec;
  s.evaluated = true;
  return quest_m28c::ShskipRecEvaluated(s.stats, s.title_hold, real_redraw);
}
// After the block: a held frame keeps the map whatever else the frame is (night, no data, diagnostic: the draws are
// gone); the line every 150 arm frames.
inline void M28ShskipFrameEnd(bool& quest_skip_shadows, bool quest_shadows_off) {
  auto& s = g_m28_shskip_rec;
  if (!s.evaluated) {
    ++s.stats.noeval;
    if (s.title_hold) {
      ++s.stats.noeval_hold;
      if (quest_shadows_off) ++s.stats.night_hold;
    }
  }
  if (s.title_hold) quest_skip_shadows = true;
  else ++s.stats.redraw_frames;
  if (s.stats.frames >= quest_m28c::kLineFrames) {
    QcpuLogLines({quest_m28c::ShskipRecLine(++s.window, s.cvar, s.stats)});
    s.stats = {};
  }
}
// After NdShtFrameBegin on an arm frame with SH1 on: is the frame held (its window and R0 were not captured)?
inline bool M28ShskipHeld() { return g_m28_shskip_rec.title_hold; }
// NdShtEndFrame (quest/deferred/nd_sh_tail.inc): the chain's SB / R1 as recorded on an arm frame; seed 1 = the held
// frame's SB found the seeded window + R0, 2 = armed but no draw had SB's signature (or no chain remembered).
inline void M28ShskipNoteTail(bool sb_recorded, bool r1_recorded, bool r1_copy, uint32_t seed) {
  auto& s = g_m28_shskip_rec;
  if (!s.frame_on) return;
  if (seed == 1) ++s.stats.seeded;
  else if (seed == 2) ++s.stats.seed_miss;
  ++s.stats.tail_frames;
  if (r1_copy) ++s.stats.r1_copy;
  if (!s.title_hold) return;
  ++s.stats.tail_hold;
  if (sb_recorded) ++s.stats.sb_rec_hold;
  if (r1_recorded) ++s.stats.r1_rec_hold;
}
// A shadow-target draw in the recorder loop of an arm frame (the window just opened / stayed open at a draw).
inline void M28ShskipNoteShadowDraw() {
  auto& s = g_m28_shskip_rec;
  if (s.title_hold) ++s.stats.leak_draws;
  else ++s.stats.redraw_draws;
}

// ---- (2) nodrain (the thread that runs FinishPresent: the recorder, or the worker without pipelining) ----
struct M28NodrainState {
  uint32_t bits = 0;
  uint64_t window = 0;
  quest_m28c::Nodrain stats;
};
M28NodrainState g_m28_nodrain;

// PublishFrame's record callback, before quest_stereo::EndFrame: the frame's bits (0 = off: one cvar read).
inline uint32_t M28NodrainLatch() {
  const uint32_t bits = REXCVAR_GET(gta4_quest_m28_nodrain);
  if (!bits && !g_m28_nodrain.bits) [[likely]] return 0;
  if (bits != g_m28_nodrain.bits) {
    if (g_m28_nodrain.stats.frames) QcpuLogLines({quest_m28c::NodrainLine(++g_m28_nodrain.window, g_m28_nodrain.bits,
                                                                          g_m28_nodrain.stats)});
    g_m28_nodrain.stats = {};
    g_m28_nodrain.bits = bits;
  }
  return bits;
}
inline void M28NodrainNoteDrain(uint64_t ns) {
  auto& s = g_m28_nodrain;
  s.stats.drain.Add(ns);
  ++s.stats.frames;
  if (s.stats.frames >= quest_m28c::kLineFrames) {
    QcpuLogLines({quest_m28c::NodrainLine(++s.window, s.bits, s.stats)});
    s.stats = {};
  }
}
}  // namespace

// Bit 1: the title's present slot goes back now (as FinishPresent would after the submit and PublishFrame).
void Gta4NativeGraphicsSystem::M28NodrainEarlyRelease() {
  bool unblocked = false;
  {
    std::lock_guard lock(render_mutex_);
    if (m28_nodrain_released_ || !queued_title_presents_) return;  // nothing queued: FinishPresent does as before
    unblocked = producer_waiting_ && queued_title_presents_ >= MaxQueuedTitlePresents();
    --queued_title_presents_;
    m28_nodrain_released_ = true;
  }
  m28_nodrain_release_ns_ = QcpuNowNs();
  ++g_m28_nodrain.stats.early;
  if (unblocked) ++g_m28_nodrain.stats.unblocked;
  render_condition_.notify_all();
}
// FinishPresent under render_mutex_: true when the slot already went back (the decrement is skipped).
bool Gta4NativeGraphicsSystem::M28NodrainConsumeRelease() {
  if (!m28_nodrain_released_) return false;
  m28_nodrain_released_ = false;
  const uint64_t now = QcpuNowNs();
  g_m28_nodrain.stats.lead_ns += now > m28_nodrain_release_ns_ ? now - m28_nodrain_release_ns_ : 0;
  return true;
}
