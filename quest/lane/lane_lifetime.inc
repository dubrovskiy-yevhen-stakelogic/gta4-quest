// gta4_quest_lane bit 2: the recorder_done lifetime protocol. Included by graphics_system.cpp inside
// rex::graphics::gta4_native after lane_cvars.inc (and after lean_builder.inc: QuestLeanArena is complete here).
//
// WHY. Slot reuse and intern / X eviction are keyed on the worker's progress only (quest_lean_worker_done_, stored at
// the worker's Present, before the recorder records that frame). A recorder that reads records (M2 / M3) needs its own
// cursor: quest_lean_recorder_done_, stored after FinishPresent's PublishFrame (whose RecordNativeFrame recorded the
// frame the Present closes) -- always, one relaxed store per frame. Under bit 2 the producer's readers' cursor is
// LaneDone(worker_done, recorder_done) (lane_types.h: the older by int32 serial difference; a cursor of 0 = nothing
// passed yet = nothing released) at every former worker_done site of lean_builder.inc: the producer reset at a mode
// change, the X eviction (QuestXfBeginFrame), the slot release and the LRU eviction of QuestLeanBeginProducerFrame.
//
// M2 CONSTRAINT. The store happens on the recorder thread right after RecordNativeFrame; with
// gta4_quest_m1_async_submit 1 the frame's End / Submit and its last tape chunks still run on GtaVkPlay after it. So
// recorder_done covers the RECORDER's reads only: a lane draw's tape / submit job must copy what it needs from a
// record, an interned object or the arena constants into the tape (as every tape job does today) and keep no pointer
// into them. A job that must keep one moves this store to the async tail's "submitted" marker first.
//
// WHAT CANNOT GO WRONG. The gate only ever waits longer: a slot not released makes the title skip lean capture for
// that frame (kQuestLeanBuildFramesSkipped, the old path for every draw: a CPU cliff, never a hang); "skip=" counts
// those frames, "skip_would=" counts frames today's gate (bit 2 off) opened although the recorder still held the slot
// (what bit 2 would cost), "slot_hw" / "slot_hw_w" the most slots in use at an open under the gate used / the worker
// alone. A tripwire, not an expectation: skip must stay 0 (if not: 6 slots, else M2 is blocked).
// Check frames (gta4_quest_lane_check) poison a released slot's previous records with 0xA5 before the producer
// reuses it, so a late reader (M2+) reads garbage instead of a plausible stale record.

// The producer's readers' cursor (QuestLeanBeginProducerFrame / the mode latch; command_capture_mutex_).
uint32_t Gta4NativeGraphicsSystem::LaneLeanDone(uint32_t worker_done) const {
  if (!(lane_bits_p_ & quest_lane::kBitLifetime)) [[likely]] return worker_done;
  return quest_lane::LaneDone(worker_done, quest_lean_recorder_done_.load(std::memory_order_acquire));
}

// QuestLeanBeginProducerFrame, first thing (the frame's latch; one cvar read per producer frame). A latch change
// restarts the slot high-water marks (their only writer is this thread): a line's slot_hw belongs to the latch it
// was taken under, not to the session.
void Gta4NativeGraphicsSystem::LaneProducerLatch() {
  const uint32_t bits = REXCVAR_GET(gta4_quest_lane);
  const uint32_t check = bits ? LaneCheckPeriod() : 0u;
  if (bits != lane_bits_p_ || check != lane_check_p_) [[unlikely]] {
    g_lane_p_slot_hw.store(0, std::memory_order_relaxed);
    g_lane_p_slot_hw_w.store(0, std::memory_order_relaxed);
  }
  lane_bits_p_ = bits;
  lane_check_p_ = check;
}

// QuestLeanBeginProducerFrame, after the release decision of `arena` for lean frame `frame` (`done` = LaneLeanDone).
void Gta4NativeGraphicsSystem::LaneProducerSlotOpen(QuestLeanArena& arena, uint32_t frame, uint32_t done,
                                                    bool released) {
  if (!lane_bits_p_) [[likely]] return;
  const uint32_t worker_done = quest_lean_worker_done_.load(std::memory_order_acquire);
  const uint32_t recorder_done = quest_lean_recorder_done_.load(std::memory_order_acquire);
  const uint32_t both = quest_lane::LaneDone(worker_done, recorder_done);
  // In use at this open: the frames (done, frame - 1] still held plus this one.
  LaneMax(g_lane_p_slot_hw, quest_lane::LaneSlotsInUse(frame, done));
  LaneMax(g_lane_p_slot_hw_w, quest_lane::LaneSlotsInUse(frame, worker_done));
  if (!released) {
    LaneBump(g_lane_p_skip);
    return;
  }
  // Opened by today's gate although the recorder had not finished the slot's last frame.
  if (arena.frame && int32_t(both - arena.frame) < 0) LaneBump(g_lane_p_skip_would);
  // Check frames under bit 2: the previous frame's records are dead to every reader -- make a late read visible.
  if ((lane_bits_p_ & quest_lane::kBitLifetime) && quest_lane::LaneCheckFrame(frame, lane_check_p_) && arena.draws &&
      arena.draw_count) [[unlikely]] {
    std::memset(static_cast<void*>(arena.draws), 0xA5, size_t(arena.draw_count) * sizeof(QuestLeanDraw));
    LaneBump(g_lane_p_poison);
  }
}

// RecordNativeFrame, first thing: the recorder's latch.
void Gta4NativeGraphicsSystem::LaneRecorderLatch() {
  lane_r_census_ = (REXCVAR_GET(gta4_quest_lane) & quest_lane::kBitCensus) != 0;
  LaneM20RecorderLatch();  // M2-0 (lane_m20.inc): the frame's would-be tails (latched by the worker with the frame)
}

// FinishPresent, after PublishFrame (its RecordNativeFrame recorded the frame this Present closes; a TextureLock
// flush records part of a lean frame earlier, the Present the rest): every record of `lean_frame` and before is
// behind the recorder.
void Gta4NativeGraphicsSystem::LaneRecorderDone(uint32_t lean_frame) {
  if (lean_frame) quest_lean_recorder_done_.store(lean_frame, std::memory_order_release);
}

// NdAfHeadSkip: a member the recorder did not record (its head's run drew it) -- bit 1's served-member count (and
// M2-0's served would-be member, lane_m20.inc).
void Gta4NativeGraphicsSystem::LaneNoteHeadSkip(const NativeCommand& member) {
  LaneBump(g_lane_r_skip);
  if (lane_m20_r_) [[unlikely]] LaneM20Served(member);
}
