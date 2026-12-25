// = M1 "async End + Submit on GtaVkPlay" (pure logic quest/stereo/m1_async_submit.h, host test
// quest/stereo/tests/m1_async_submit_tests.cpp). Included by graphics_system.cpp inside rex::graphics::gta4_native
// after m28/m28_ceiling.inc (QcpuNowNs / QcpuLogLines).
//
// gta4_quest_m1_async_submit (hot, latched by the recorder per title frame; default 1: it shortens the recorder's
// frame; 0 = the synchronous End + Submit exactly as before):
//   1  The frame's end on the recorder no longer waits for GtaVkPlay (quest_stereo::EndFrame's Drain = end_wait,
//      ~3.0-3.6 ms on the desk) nor runs vkEndCommandBuffer + vkQueueSubmit (~1 ms). At today's submit point the
//      recorder RESERVES the submission (the tracker's fence + id: every stamp keyed on the id -- slot ring, flight
//      resources, descriptor working sets, constant arenas, lean ring, completion -- is exactly today's) and hands a
//      TAIL to quest_stereo::EndFrameAsync, the frame's last deferred call. GtaVkPlay runs it after the frame's last
//      command: vkEndCommandBuffer, vkQueueSubmit with the reserved fence (+ the mailbox image's timeline when the
//      queues are separated), then the presenter's deferred publication (ready := image), then the title's present
//      slot (queued_title_presents_) and the guest frame-complete word -- both still AFTER the submit, as today --
//      and last the "submitted" marker that releases every waiter.
//   2  Oracle: mode 1, but the recorder joins the tail at once (timing ~ today, same results; the presenter then
//      takes its early-completion path).
// Waits (bounded by PROGRESS, quest_m1::ProgressWatch: GtaVkPlay's chunks played + the tail's steps; a waiter
// aborts (fail fast) only when that counter has not moved for gta4_quest_m1_async_submit_abort_ms while a tail is
// outstanding -- a heavy frame still playing never trips. Soft trip = the TAIL's own duration (End + Submit + post,
// after the frame's last command played) past _trip_ms -> async off, sticky, the first one logged with the backlog):
//   depth  before reserving: the previous tail ran (at most one tail in flight; normally already true).
//   W1     the tracker's SubmitGate: a fence of a reserved id is never polled / waited before its vkQueueSubmit.
//   W2     QuestM1Barrier: every refused frame (before its slot is activated), the sync path before its submit, the
//          worker's recorder-sync commands (texture lock flush + readback, device / shader events), recovery,
//          teardown, the readback submit.
//   W3     the stereo BeginFrame drains GtaVkPlay before an eye-size change (stereo_tape.cpp; the same progress
//          rule and abort, slow ones counted as w3_slow).
// A tail whose End or Submit fails is FATAL: the reserved id already carries every per-submission stamp (A-full /
// gcull blocks, rings, layouts), so "drop the frame and go on" would leave them believing the frame ran. The tail
// signals its fence by an empty submit (nothing waits forever), then gpu_flight::Fail + abort.
// Publication oracle (independent of the tail's step counter): the presenter checks every publication of a deferred
// image against the "submitted" marker the tail sets right after vkQueueSubmit (pub_before_submit, must stay 0).
// The frame's commands are retired one frame later (after its tail ran): ClearNativeFrameCommands' hold.
// Line (GTA4CPU, every 300 title frames while the cvar or gta4_quest_m1_async_submit_stats is on; see
// quest_m1::Line): recorder end/submit time on the critical path, tail time on GtaVkPlay, lag, backlog, waits, the
// order oracle's counters (must stay 0: order_bad id_bad retire_bad violations; faults; soft_trips) and refusals.
// Negative controls (gta4_quest_m1_async_submit_nc, never in fps runs; one frame per line window):
//   1 the tail publishes BEFORE its submit (skipped with separated queues: a timeline wait-before-signal; mode 1: it
//     first waits up to 50 ms for the image to be parked, so the publication really happens before the submit)
//     -> pub_before_submit (the presenter's independent check) and order_bad
//   2 the tail releases the title's present slot before its submit -> order_bad
//   3 the tail sleeps trip_ms + 50 ms first -> the tail trips soft: soft_trips=1, async goes sticky-off.
REXCVAR_DEFINE_UINT32(gta4_quest_m1_async_submit, 1, "GTA IV/Graphics/Native Renderer",
                      "= M1 async End + Submit: 0 = the synchronous path; 1 (default) = the "
                      "frame's vkEndCommandBuffer / vkQueueSubmit / "
                      "publication / title release run on GtaVkPlay after its last command (the recorder does not "
                      "wait); 2 = oracle: as 1 but joined at once.")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m1_async_submit_stats, 0, "GTA IV/Graphics/Native Renderer",
                      "1 = the GTA4CPU m1 line (recorder end/drain/End/submit split) also with "
                      "gta4_quest_m1_async_submit 0 (M1-0 ceiling measurement)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m1_async_submit_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "Negative controls (never in fps runs), one frame per line window: 1 publish before "
                      "submit, 2 title release before submit, 3 delay a tail past the soft trip")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m1_async_submit_trip_ms, 100, "GTA IV/Graphics/Native Renderer",
                      "A GtaVkPlay tail (End + Submit + publication) longer than this turns async off "
                      "(sticky until the cvar goes 0) and is logged")
    .range(10, 2000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m1_async_submit_abort_ms, 3000, "GTA IV/Graphics/Native Renderer",
                      "A wait for a GtaVkPlay tail during which GtaVkPlay made no progress for this long aborts "
                      "the process (GtaVkPlay stuck; fail fast instead of a hung headset)")
    .range(500, 60000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
thread_local bool t_quest_m1_recorder = false;  // set by FrameRecorderMain (GtaRecorder)
inline void QuestM1Max(std::atomic<uint64_t>& slot, uint64_t value) {
  uint64_t old = slot.load(std::memory_order_relaxed);
  while (old < value && !slot.compare_exchange_weak(old, value, std::memory_order_relaxed)) {
  }
}
// quest_stereo's W3 abort (GtaVkPlay without progress before an eye-size change): the flight record first.
void QuestM1StereoFatal(const char* site, uint64_t a, uint64_t b) { gpu_flight::Fail(site, -1, a, b, 0); }
}  // namespace

struct Gta4NativeGraphicsSystem::QuestM1State final : ui::vulkan::VulkanSubmissionTracker::SubmitGate {
  Gta4NativeGraphicsSystem* gs = nullptr;
  std::mutex mutex;
  std::condition_variable cv;
  // The reserved submission id whose tail has not run (0: none; at most one: the depth wait).
  std::atomic<uint64_t> outstanding{0};
  std::atomic<uint64_t> last_submitted{0};
  std::atomic<bool> sticky{false};
  std::atomic<bool> soft_logged{false};  // the first soft trip of the process is logged with the backlog
  std::array<std::atomic<uint64_t>, quest_m1::kCounterCount> c{};
  std::array<std::atomic<uint64_t>, quest_m1::kRefuseCount> refused{};
  // Recorder thread only.
  uint32_t mode = 0, nc = 0;
  bool line_on = false;
  bool nc_fired = false;  // this window's negative control frame went out
  uint64_t window = 0, w3_seen = 0, w3_slow_seen = 0;
  // ClearNativeFrameCommands' hold (recorder, or the worker while the recorder is idle).
  struct Held {
    std::vector<NativeCommandPool<NativeCommand>::Owner> batch;
    std::shared_ptr<void> pins;
    quest_ret::Latch latch{};
    uint64_t id = 0;
    bool valid = false;
  } held;

  bool Submitted(uint64_t submission) const override {
    const uint64_t o = outstanding.load(std::memory_order_acquire);
    return !o || submission < o;
  }
  void AwaitSubmitted(uint64_t) override { gs->QuestM1Barrier(quest_m1::kGateWaits); }
};

struct Gta4NativeGraphicsSystem::QuestM1Tail {
  std::shared_ptr<QuestM1State> state;
  const ui::vulkan::VulkanDevice* device = nullptr;
  ui::Presenter* presenter = nullptr;
  std::array<VkCommandBuffer, 2> list{};  // {pre-command buffer?, frame} as NdGcSubmitList(NdAfBlockSubmitList())
  ui::vulkan::ImageAccessTicket ticket{};
  VkFence fence = VK_NULL_HANDLE;
  uint64_t submission = 0, token = 0, handoff_ns = 0;
  uint32_t frame = 0, guest_device = 0, slot = 0, nc = 0, mode = 0;
  bool title_release = false;
};

// The refresh callback's first decision (before the slot is activated). Refused frames wait for every handed-off
// tail here (W2), so their slot reuse, pool resets, fence waits and submits follow it in queue order.
uint32_t Gta4NativeGraphicsSystem::QuestM1PlanFrame(const PresentCommand& present, uint32_t effective_frame_slots,
                                                    bool diagnostics) {
  const uint32_t mode = REXCVAR_GET(gta4_quest_m1_async_submit);
  const bool stats = REXCVAR_GET(gta4_quest_m1_async_submit_stats) != 0;
  if (!mode && !stats && !m1_) [[likely]] return quest_m1::kOff;
  if (!m1_) {
    m1_ = std::make_shared<QuestM1State>();
    m1_->gs = this;
    quest_stereo::SetM1FatalHook(&QuestM1StereoFatal);
  }
  QuestM1State& s = *m1_;
  const bool recorder = t_quest_m1_recorder;
  if (recorder && present.device) {
    if (mode != s.mode) {
      if (!mode && s.sticky.exchange(false))
        QcpuLogLines({"GTA4CPU m1-event sticky off cleared (cvar 0); 1 re-arms async"});
      s.mode = mode;
    }
    s.nc = REXCVAR_GET(gta4_quest_m1_async_submit_nc);
    s.line_on = mode || stats;
    quest_stereo::SetM1Armed(mode != 0 && !s.sticky.load(std::memory_order_relaxed),
                             REXCVAR_GET(gta4_quest_m1_async_submit_trip_ms),
                             REXCVAR_GET(gta4_quest_m1_async_submit_abort_ms));
  }
  quest_m1::FrameFacts f;
  f.mode = mode;
  f.sticky = s.sticky.load(std::memory_order_relaxed);
  f.title_present = present.device != 0;
  f.recorder_thread = recorder && pipelined_recording_;
  f.frame_slots = effective_frame_slots;
  f.diagnostics = diagnostics;
  f.temporal = temporal_active_ || temporal_generated_frame_.has_generated_frame;
  f.presenter_deferrable = mode && presenter_ && rex::cvar::Query<uint32_t>("gta4_frame_limit") == 0 &&
                           presenter_->GuestOutputPublicationDeferrable();
  f.nodrain = REXCVAR_GET(gta4_quest_m28_nodrain) != 0;
  f.async_retire = REXCVAR_GET(gta4_native_async_command_retire);
  const uint32_t why = quest_m1::Plan(f);
  if (why != quest_m1::kOk) {
    if (mode && present.device) s.refused[why].fetch_add(1, std::memory_order_relaxed);
    QuestM1Barrier(quest_m1::kBarrierWaits);
  }
  return why;
}

void Gta4NativeGraphicsSystem::QuestM1Barrier(uint32_t site) {
  QuestM1State* s = m1_.get();
  if (!s || !s->outstanding.load(std::memory_order_acquire)) [[likely]] return;
  const uint64_t t0 = QcpuNowNs();
  // Fail fast only on a STALL: GtaVkPlay's progress (chunks played + the tail's steps) not moving for abort_ms while
  // the tail is outstanding. How long this caller waited does not matter (frame N's remaining playback can be long).
  const uint64_t hard_ns = uint64_t(REXCVAR_GET(gta4_quest_m1_async_submit_abort_ms)) * 1000000ull;
  quest_m1::ProgressWatch watch;
  watch.Observe(quest_stereo::PlayProgress(), t0);
  {
    std::unique_lock<std::mutex> lock(s->mutex);
    while (const uint64_t id = s->outstanding.load(std::memory_order_acquire)) {
      s->cv.wait_for(lock, std::chrono::milliseconds(2));
      const uint64_t stalled = watch.Observe(quest_stereo::PlayProgress(), QcpuNowNs());
      if (quest_m1::StallFatal(stalled, hard_ns)) [[unlikely]] {
        REXLOG_ERROR("gta4-m1: M1 TRIPPED: GtaVkPlay made no progress for {} ms with the tail of submission {} "
                     "outstanding (site {}, waited {} ms, backlog {}); aborting (fail fast)",
                     stalled / 1000000, id, site, (QcpuNowNs() - t0) / 1000000, quest_stereo::DeferBacklog());
        gpu_flight::Fail("m1.tail-stall", -1, id, uint64_t(site), stalled);
        QcpuLogLines({"GTA4CPU m1-event TRIPPED abort"});
        std::abort();
      }
    }
  }
  if (site + 1 < quest_m1::kCounterCount) {
    s->c[site].fetch_add(1, std::memory_order_relaxed);
    s->c[site + 1].fetch_add(QcpuNowNs() - t0, std::memory_order_relaxed);
  }
}

void Gta4NativeGraphicsSystem::QuestM1TitleRelease(uint32_t device, uint32_t frame) {
  {
    std::lock_guard lock(render_mutex_);
    if (queued_title_presents_) --queued_title_presents_;
  }
  render_condition_.notify_all();
  SignalGuestFrameComplete(device, frame);
}

// GtaVkPlay (or the recorder, when EndFrameAsync refused after the reservation): the frame's End + Submit and what
// must follow the submit. `command_buffer` is the frame's (the chunk's) command buffer.
void Gta4NativeGraphicsSystem::QuestM1RunTail(QuestM1Tail& t, VkCommandBuffer command_buffer) {
  QuestM1State& s = *t.state;
  const uint64_t t0 = QcpuNowNs();
  const uint64_t lag = t0 > t.handoff_ns ? t0 - t.handoff_ns : 0;
  s.c[quest_m1::kLagNs].fetch_add(lag, std::memory_order_relaxed);
  QuestM1Max(s.c[quest_m1::kLagMaxNs], lag);
  quest_m1::TailOrder order;
  uint32_t step = 0;
  bool publish = t.token != 0, release = t.title_release;
  if (t.nc) [[unlikely]] {
    s.c[quest_m1::kNcFired].fetch_add(1, std::memory_order_relaxed);
    if (t.nc == 1 && publish && !t.ticket.semaphore) {
      // A real early publication: in mode 1 wait (bounded) until the presenter parked the image, so the tail's
      // Complete publishes it now, before the submit (not the presenter later, as an early completion would).
      if (t.mode == 1) {
        for (int i = 0; i < 50 && !t.presenter->DeferredGuestOutputPublicationParked(t.token); ++i)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      t.presenter->CompleteDeferredGuestOutputPublication(t.token, true);
      order.publish = ++step;
      publish = false;
    } else if (t.nc == 2 && release) {
      QuestM1TitleRelease(t.guest_device, t.frame);
      order.release = ++step;
      release = false;
    } else if (t.nc == 3) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(REXCVAR_GET(gta4_quest_m1_async_submit_trip_ms) + 50));
    }
  }
  const auto& dfn = t.device->functions();
  quest_stereo::NotePlayProgress();  // the waits' stall detector: the tail started
  const uint64_t e0 = QcpuNowNs();
  VkResult result = dfn.vkEndCommandBuffer(command_buffer);
  const uint64_t e1 = QcpuNowNs();
  quest_stereo::NotePlayProgress();
  gpu_flight::Record("native.command-buffer-end", NativeVulkanHandleIdentity(command_buffer), t.submission,
                     t.frame, t.slot, 1, int32_t(result));
  VkSubmitInfo submit_info{};
  submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit_info.commandBufferCount = t.list[1] ? 2 : 1;
  submit_info.pCommandBuffers = t.list.data();
  ui::vulkan::ImageAccessSubmit image_access_submit;
  if (result == VK_SUCCESS && !image_access_submit.Attach(submit_info, t.ticket))
    result = VK_ERROR_INITIALIZATION_FAILED;
  {
    auto queue = t.device->AcquireQueue(t.device->queue_family_native_offscreen(), 0);
    if (result == VK_SUCCESS) {
      gpu_flight::Record("native.queue-submit-begin", NativeVulkanHandleIdentity(command_buffer), t.submission,
                         t.frame, t.slot, NativeVulkanHandleIdentity(t.fence));
      result = dfn.vkQueueSubmit(queue.queue(), 1, &submit_info, t.fence);
    }
    if (result != VK_SUCCESS) [[unlikely]] {
      // FATAL (below). The id is reserved and every per-submission stamp is committed (A-full / gcull blocks of the
      // pre-command buffer that never ran, rings, image layouts): continuing would draw from GPU memory never
      // written. First the fence (every slot / completion wait) and the mailbox image's timeline value are signalled
      // by an empty submission, so nothing waits forever while the process goes down.
      VkSubmitInfo signal_info{};
      signal_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
      ui::vulkan::ImageAccessSubmit signal_access;
      const bool attached = signal_access.Attach(signal_info, t.ticket);
      const VkResult signal =
          attached ? dfn.vkQueueSubmit(queue.queue(), 1, &signal_info, t.fence) : VK_ERROR_INITIALIZATION_FAILED;
      if (signal != VK_SUCCESS) {
        REXLOG_ERROR("gta4-m1: M1 TRIPPED: submission {} failed ({}) and its fence cannot be signalled ({}); "
                     "aborting (fail fast)",
                     t.submission, int32_t(result), int32_t(signal));
        gpu_flight::Fail("m1.tail-signal", int32_t(signal), NativeVulkanHandleIdentity(command_buffer),
                         t.submission, t.frame);
        std::abort();
      }
    }
  }
  gpu_flight::Record("native.queue-submit-end", NativeVulkanHandleIdentity(command_buffer), t.submission, t.frame,
                     t.slot, 0, int32_t(result));
  if (result != VK_SUCCESS) [[unlikely]] {
    s.c[quest_m1::kFaults].fetch_add(1, std::memory_order_relaxed);
    REXLOG_ERROR("gta4-m1: M1 TRIPPED: End / Submit of submission {} frame {} failed ({}); its stamps are committed, "
                 "so the frame cannot be dropped: fence signalled by an empty submit, aborting (fail fast)",
                 t.submission, t.frame, int32_t(result));
    gpu_flight::Fail("m1.tail-submit", int32_t(result), NativeVulkanHandleIdentity(command_buffer), t.submission,
                     t.frame);
    QcpuLogLines({"GTA4CPU m1-event TRIPPED abort (tail submit failed)"});
    std::abort();
  }
  quest_stereo::NotePlayProgress();
  // The presenter's independent publication check: this submission's vkQueueSubmit returned.
  if (t.token) t.presenter->NoteDeferredGuestOutputSubmitted(t.submission);
  order.submit = ++step;
  const uint64_t e2 = QcpuNowNs();
  if (publish) {
    t.presenter->CompleteDeferredGuestOutputPublication(t.token, true);
    order.publish = ++step;
  }
  if (release) {
    QuestM1TitleRelease(t.guest_device, t.frame);
    order.release = ++step;
  }
  if (t.submission <= s.last_submitted.load(std::memory_order_relaxed))
    s.c[quest_m1::kIdBad].fetch_add(1, std::memory_order_relaxed);
  order.marker = ++step;
  if (!quest_m1::OrderOk(order)) s.c[quest_m1::kOrderBad].fetch_add(1, std::memory_order_relaxed);
  const uint64_t e3 = QcpuNowNs();
  // Soft trip on the tail's OWN duration (it started after the frame's last command played): GtaVkPlay is slow at
  // End + Submit + post itself, not merely busy with a heavy frame. Async goes sticky-off; the first trip is logged.
  const uint64_t soft_ns = uint64_t(REXCVAR_GET(gta4_quest_m1_async_submit_trip_ms)) * 1000000ull;
  if (quest_m1::TailSlow(e3 - t0, soft_ns)) [[unlikely]] {
    s.c[quest_m1::kSoftTrips].fetch_add(1, std::memory_order_relaxed);
    const bool was_sticky = s.sticky.exchange(true);
    if (!s.soft_logged.exchange(true) || !was_sticky) {
      REXLOG_ERROR("gta4-m1: soft trip: the tail of submission {} frame {} took {} ms (End {} ms, submit {} ms, "
                   "post {} ms; lag {} ms, backlog {}); async submit off until gta4_quest_m1_async_submit goes 0",
                   t.submission, t.frame, (e3 - t0) / 1000000, (e1 - e0) / 1000000, (e2 - e1) / 1000000,
                   (e3 - e2) / 1000000, lag / 1000000, quest_stereo::DeferBacklog());
    }
  }
  s.c[quest_m1::kTailNs].fetch_add(e3 - t0, std::memory_order_relaxed);
  s.c[quest_m1::kTailEndNs].fetch_add(e1 - e0, std::memory_order_relaxed);
  s.c[quest_m1::kTailSubmitNs].fetch_add(e2 - e1, std::memory_order_relaxed);
  s.c[quest_m1::kTailPostNs].fetch_add(e3 - e2, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.last_submitted.store(t.submission, std::memory_order_relaxed);
    s.outstanding.store(0, std::memory_order_release);
  }
  s.cv.notify_all();
}

// ClearNativeFrameCommands of an async frame: its commands (and pins) wait for the next clear, by which time its
// tail ran (depth wait / barrier), so nothing GtaVkPlay may still read is recycled under it.
void Gta4NativeGraphicsSystem::QuestM1HoldRetire(std::vector<NativeCommandPool<NativeCommand>::Owner>&& batch,
                                                 std::shared_ptr<void> pins, const quest_ret::Latch& latch) {
  QuestM1State& s = *m1_;
  s.held.batch = std::move(batch);
  s.held.pins = std::move(pins);
  s.held.latch = latch;
  s.held.id = s.outstanding.load(std::memory_order_acquire);
  s.held.valid = true;
}
void Gta4NativeGraphicsSystem::QuestM1ReleaseHeldRetire() {
  QuestM1State* s = m1_.get();
  if (!s || !s->held.valid) return;
  if (s->held.id && !s->Submitted(s->held.id)) {
    s->c[quest_m1::kRetireBad].fetch_add(1, std::memory_order_relaxed);  // must stay 0: the depth wait / barrier
    QuestM1Barrier(quest_m1::kBarrierWaits);
  }
  command_retirer_.Retire(std::move(s->held.batch), std::move(s->held.pins), s->held.latch);
  s->held = {};
}

// The recorder, after the frame's submit (sync) or hand-off (async), title frames only.
void Gta4NativeGraphicsSystem::QuestM1FrameStats(uint64_t rec_end_ns, uint64_t drain_ns, uint64_t cb_end_ns,
                                                 uint64_t submit_ns, bool async, bool join) {
  QuestM1State& s = *m1_;
  auto& c = s.c;
  c[quest_m1::kFrames].fetch_add(1, std::memory_order_relaxed);
  c[quest_m1::kRecEndNs].fetch_add(rec_end_ns, std::memory_order_relaxed);
  QuestM1Max(c[quest_m1::kRecEndMaxNs], rec_end_ns);
  if (async) {
    c[quest_m1::kAsync].fetch_add(1, std::memory_order_relaxed);
    if (join) c[quest_m1::kJoin].fetch_add(1, std::memory_order_relaxed);
  } else {
    c[quest_m1::kSyncFrames].fetch_add(1, std::memory_order_relaxed);
    c[quest_m1::kRecDrainNs].fetch_add(drain_ns, std::memory_order_relaxed);
    c[quest_m1::kRecCbEndNs].fetch_add(cb_end_ns, std::memory_order_relaxed);
    c[quest_m1::kRecSubmitNs].fetch_add(submit_ns, std::memory_order_relaxed);
  }
  if (c[quest_m1::kFrames].load(std::memory_order_relaxed) < quest_m1::kLineFrames) return;
  if (presenter_) {
    const auto p = presenter_->TakeDeferredPublicationStats();
    c[quest_m1::kRetracts].fetch_add(p.retracted, std::memory_order_relaxed);
    c[quest_m1::kEarly].fetch_add(p.early, std::memory_order_relaxed);
    c[quest_m1::kViolations].fetch_add(p.violations, std::memory_order_relaxed);
    c[quest_m1::kPubBeforeSubmit].fetch_add(p.publish_before_submit, std::memory_order_relaxed);
    c[quest_m1::kTodayHeld].fetch_add(p.today_held, std::memory_order_relaxed);
  }
  const uint64_t w3 = quest_stereo::AsyncW3Drains();
  c[quest_m1::kW3Drains].fetch_add(w3 - s.w3_seen, std::memory_order_relaxed);
  s.w3_seen = w3;
  const uint64_t w3_slow = quest_stereo::AsyncW3Slow();
  c[quest_m1::kW3Slow].fetch_add(w3_slow - s.w3_slow_seen, std::memory_order_relaxed);
  s.w3_slow_seen = w3_slow;
  std::array<uint64_t, quest_m1::kCounterCount> values{};
  std::array<uint64_t, quest_m1::kRefuseCount> refused{};
  for (uint32_t i = 0; i < quest_m1::kCounterCount; ++i) values[i] = c[i].exchange(0, std::memory_order_relaxed);
  for (uint32_t i = 0; i < quest_m1::kRefuseCount; ++i) refused[i] = s.refused[i].exchange(0, std::memory_order_relaxed);
  QcpuLogLines({quest_m1::Line(++s.window, s.mode, s.nc, s.sticky.load(std::memory_order_relaxed), values.data(),
                               refused.data())});
  s.nc_fired = false;
}
