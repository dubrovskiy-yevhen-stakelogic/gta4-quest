// T-hold, renderer side (pure logic quest/m28/m28_thold.h, host test quest/m28/tests/run_m28_thold_tests.sh; the
// title side in gta4-recomp/src/gta4_native_hooks.cpp). Included by graphics_system.cpp inside
// rex::graphics::gta4_native after deferred/nd_sh_held.inc (it reads SH1's remembered chain for O-HOLD). Everything
// is off by default.
//
// The title owns the sun-shadow hold decision (gta4_quest_thold 1, input I0 = the last complete postfx env): exactly
// once per title frame, on the Present thread, at the first command into the shadow targets (or at the Present when
// none reached its hooks), before that command is captured. On a hold it does not capture the shadow window (the
// recorder's own drop rule, mirrored on the guest device state, as the shskip arm); at night it drops the shadow
// draws (the recorder's shadows_off). The decision travels as the command kQuestShadowDecision (op 1, a
// quest_thold::Record): the worker keeps it in the frame's metadata (TholdWorkerRecord; never retained, so the
// recorder's loop, A-full, P5 and SH1 never see it and the Vulkan stream of a redraw frame is the base one) with the
// index of the next assembled command (S1's held_mark); the metadata slots swap with the frames (SwapAssemblyFrame).
// The recorder executes the verdict instead of its rule (TholdExecute; ShHeldM12 / NdCshNoteCamera get the record's
// inputs and clock) and checks the invariants (quest_thold::RecMachine): no_record, tag_mismatch, verify_bad
// (gta4_quest_thold_verify), hold_leak, hold_invalid, redraw_no_window, serial_bad, s1_serial_bad, hold_after_force
// (the recorder's own view), O-HOLD (13 / 15 generations and write counters of SH1 since the last executed redraw).
// Faults (hold_invalid once per incident, hold_leak of non-replayed DIPs after the record's position, judged with the
// next record's cross-thread count) feed a session fuse (3 in 600 frames -> the title stops owning until the process
// ends; not while the faulting record carries a negative control).
// Feedback renderer -> title: ExecuteTitleCommand(kQuestShadowDecision, op 2) once per title Present while any
// switch is on (TholdExecuteFeedback): the switches, the parameters, diag, killed, the force serial. The recorder
// raises force (at most once per incident: none while one is pending) on hold_invalid, serial_bad, s1_serial_bad,
// ohold_bad, a redraw without its window, a redraw record that was not executed (rec_lost / rec_unrecorded /
// rec_overwritten), a device reset, a hold executed on a diagnostic frame, and every 300 frames under
// gta4_quest_thold_neg 5 / 6.
// Flush parts (a texture lock's device-0 Present): a part before the record of an owning title draws everything
// without the own rule (kPreRecord), a part after it gets the frame's live verdict; a flush part's record that was
// never executed still governs the rest of its title frame.
// Cvars (hot reload, default 0 = off: no record, no tag, today's rule; the recorder pays a few cvar reads per frame
// once a feedback query allocated the state, the title one relaxed load per draw / clear / resolve):
//   gta4_quest_thold        1 T1 (I0); 2 / 3 (I1 / I2) are not in slice 1 and run as 1
//   gta4_quest_thold_probe  P-T0 bits 1 no-data reasons (title env sources + recorder), 2 env sequence at the first
//                           shadow command / Present, 4 kCurrentViewportGlobal vs SceneToGBuffer vs env
//   gta4_quest_thold_verify 1 the recorder replays on the record (verify_ok / verify_bad)
//   gta4_quest_thold_sbr    1 T2: the verdict before PrepareFrameTextures, no R1 swap planned on hold frames
//   gta4_quest_thold_phase  1 C0a / C0c census of the T3 candidate (title, GTA4ND m28-thold-phase); 2 = 1 (the skip
//                           is not in slice 1)
//   gta4_quest_thold_neg    negative controls N1..N6 (quest_thold::Neg; 4 = no effect); 7 / 8 / 9 = T3's (title only)
// Lines: GTA4CPU m28-thold (recorder, every 150 title frames), m28-thold-pt0-rec (probe bit 1); the title's
// m28-thold-title / m28-thold-pt0 (GTA4CPU) and m28-thold-phase (GTA4ND).
#include "nfg/n3.h"  // N3 bits (TholdBeforePrepare: A1 / A2); pure, std only

REXCVAR_DEFINE_UINT32(gta4_quest_thold, 1, "GTA IV/Graphics/Shadows",
                      "T-hold: the title decides the sun-shadow hold (exact, once per frame) and does not capture "
                      "a held frame's shadow window; the recorder executes the decision record. 1 = T1 (input I0). "
                      "Supersedes gta4_quest_m28_title_shskip. "
                      "Default 1 (exact)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_probe, 0, "GTA IV/Graphics/Shadows",
                      "T-hold P-T0 probe bits (count only): 1 why the earlier version has no data (env sources / fields), 2 env "
                      "sequence at the first shadow command and the Present, 4 kCurrentViewportGlobal at the first "
                      "shadow command vs the SceneToGBuffer camera and the env")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_verify, 0, "GTA IV/Graphics/Shadows",
                      "T-hold: 1 = the recorder replays the rule on each decision record (verify_bad must be 0)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_sbr, 0, "GTA IV/Graphics/Shadows",
                      "T-hold T2: 1 = the hold verdict is known before PrepareFrameTextures and no R1 swap is "
                      "planned on hold frames (SH1 T5(b) then drops the smartblit and R1)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_phase, 0, "GTA IV/Graphics/Shadows",
                      "T-hold T3 census (title side, count only): 1 = C0a / C0c of the shadow phase candidate "
                      "sub_82524320 (logcat GTA4ND m28-thold-phase). 2 = 1 in slice 1")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_neg, 0, "GTA IV/Graphics/Shadows",
                      "T-hold negative controls: 1 drop without record / tag, 2 record hold without drop, 3 verdict "
                      "inverted every 2nd decision, 5 recorder force every 300 frames, 6 title ignores force; T3 (title "
                      "only): 7 O-T3a audit from the begin hook's entry, 8 the last cascade's end callback skipped, 9 T3's header / "
                      "landing checks fed a corrupted expectation")
    .range(0, 9)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(uint32_t(CommandType::kQuestShadowDecision) < 62, "below kQuestLeanFlushCommand (lean_builder.inc)");
static_assert(uint32_t(CommandType::kQuestShadowDecision) < 256, "the P5 record keeps the type in a byte");
static_assert(sizeof(quest_thold::Record) == sizeof(QuestShadowDecisionCommand::record));
static_assert(sizeof(quest_thold::Feedback) <= sizeof(QuestShadowFeedbackResult));

struct Gta4NativeGraphicsSystem::TholdMeta {
  // The worker's record of the frame being assembled; it follows the frame (quest_thold::Slots: SwapAssemblyFrame
  // swaps the two slots as current_frame_ / assembly_frame_). slots.frame.mark: the index of the record's window
  // place in current_frame_ (S1's held_mark).
  quest_thold::Slots slots;
  // recorder (RecordNativeFrame; the worker only between frames, while the recorder is idle)
  quest_thold::RecMachine m;
  quest_thold::PartOut part;
  bool part_has_rec = false;
  uint32_t cvar = 0, neg = 0, verify = 0, sbr = 0, probe = 0;
  uint64_t window = 0, line_frames = 0;
  quest_thold::Pt0Rec pt0;
  uint64_t pt0_window = 0;
  // feedback (read on the title thread)
  std::atomic<uint32_t> force_serial{0}, map_serial{0}, killed{0};
  void Publish() {
    force_serial.store(m.force_serial, std::memory_order_relaxed);
    map_serial.store(m.map_serial, std::memory_order_relaxed);
  }
};

namespace {
constexpr uint8_t kTholdResetOwnMap = 0x10;  // TholdFrameBegin's flag next to the PartMode
std::mutex g_thold_alloc_mutex;
int64_t TholdNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

// ExecuteTitleCommand(kQuestShadowDecision, op 2), the title thread, once per Present while a switch is on (every
// 8th Present the title reads gta4_quest_thold / _probe / _phase through the registry while all are off).
bool Gta4NativeGraphicsSystem::TholdExecuteFeedback(const void* command, size_t command_size, void* result,
                                                    size_t result_size) {
  if (command_size != sizeof(QuestShadowDecisionCommand) || result_size != sizeof(QuestShadowFeedbackResult))
    return false;
  QuestShadowDecisionCommand query;
  std::memcpy(&query, command, sizeof(query));
  if (query.op != quest_thold::kOpFeedback) return false;
  TholdMeta* t = thold_meta_.load(std::memory_order_acquire);
  if (!t) {
    std::lock_guard lock(g_thold_alloc_mutex);
    t = thold_meta_.load(std::memory_order_acquire);
    if (!t) {
      thold_meta_owner_ = std::make_shared<TholdMeta>();
      t = thold_meta_owner_.get();
      thold_meta_.store(t, std::memory_order_release);
    }
  }
  quest_thold::Feedback fb;
  fb.thold = REXCVAR_GET(gta4_quest_thold);
  fb.probe = REXCVAR_GET(gta4_quest_thold_probe);
  fb.verify = REXCVAR_GET(gta4_quest_thold_verify);
  fb.neg = REXCVAR_GET(gta4_quest_thold_neg);
  fb.sbr = REXCVAR_GET(gta4_quest_thold_sbr);
  fb.phase = REXCVAR_GET(gta4_quest_thold_phase);
  fb.m12_on = REXCVAR_GET(gta4_quest_shadow_update) == 1 && REXCVAR_GET(gta4_native_shadow_interval) == 1;
  // (ShouldCaptureDiagnosticFrame's categories: such frames take the recorder's own rule, design R5)
  fb.diag = CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) ||
            CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeProbes) ||
            CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeTranslucency);
  fb.killed = t->killed.load(std::memory_order_relaxed);
  fb.force_serial = t->force_serial.load(std::memory_order_relaxed);
  fb.map_serial = t->map_serial.load(std::memory_order_relaxed);
  fb.adaptive = REXCVAR_GET(gta4_quest_shadow_adaptive) ? 1u : 0u;
  fb.move_m = REXCVAR_GET(gta4_quest_shadow_move_m);
  fb.turn_deg = REXCVAR_GET(gta4_quest_shadow_turn_deg);
  fb.sun_deg = REXCVAR_GET(gta4_quest_shadow_sun_deg);
  fb.night_sun_z = REXCVAR_GET(gta4_quest_shadow_night_sun_z);
  fb.max_ms = REXCVAR_GET(gta4_quest_shadow_max_ms);
  // The drive cap (quest_m28c::M12DriveApply; 0 = off = today's rule)
  fb.drive_interval = uint16_t(std::min<uint32_t>(REXCVAR_GET(gta4_quest_shadow_drive_interval), 0xFFFFu));
  fb.drive_mps = float(REXCVAR_GET(gta4_quest_shadow_drive_mps));
  // drive mode only while S1 substitutes (gta4_quest_shadow_held 2); else a one-time warning line
  fb.drive_held = REXCVAR_GET(gta4_quest_shadow_held) == 2 ? 1 : 0;
  {
    static quest_m28c::M12DriveWarn warn;  // (the title's Present thread)
    if (warn.Note(fb.drive_interval, fb.drive_held != 0)) [[unlikely]]
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                          "quest-shadows-drive: gta4_quest_shadow_drive_interval %u without gta4_quest_shadow_held 2: "
                          "the drive cap is OFF (a held map would slide; T-hold title rule)",
                          unsigned(fb.drive_interval));
  }
  fb.drive_pad = M53SplitFeedback(query);  // Split (quest/m53/m53_split_rec.inc): mode in, byte out
  QuestShadowFeedbackResult out{};
  std::memcpy(out.feedback, &fb, sizeof(fb));
  std::memcpy(result, &out, sizeof(out));
  return true;
}

// The worker's case (not retained): the record goes to the metadata of the frame being assembled. Pipelined, the
// recorder may be busy with the previous part: only the assembly slot is touched (an overwrite is applied to the
// recorder's bookkeeping when the slot reaches the recorder side, TholdSwapMeta).
void Gta4NativeGraphicsSystem::TholdWorkerRecord(const NativeCommand& command) {
  TholdMeta* t = thold_meta_.load(std::memory_order_acquire);
  if (!t || command.bytes.size() < sizeof(QuestShadowDecisionCommand)) return;
  QuestShadowDecisionCommand c;
  std::memcpy(&c, command.bytes.data(), sizeof(c));
  quest_thold::Record r;
  std::memcpy(&r, c.record, sizeof(r));
  t->slots.WorkerRecord(r, uint32_t((pipelined_recording_ ? assembly_frame_ : current_frame_).size()),
                        pipelined_recording_, t->m);
}

// The Present's handoff (pipelined, the recorder idle), right before SwapAssemblyFrame: a record still in the
// recorder's slot was never reached (its part was not recorded: RecordNativeFrame / ClearGuestOutput returned early);
// the part being handed off learns whether it ends at a title Present.
void Gta4NativeGraphicsSystem::TholdBeforeHandoff(bool title_present) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  t.slots.BeforeHandoff(title_present, t.m);
}

// SwapAssemblyFrame (the recorder idle): the slots swap with the frames (a recorder_sync command's swap pair must
// not lose the assembly's record).
void Gta4NativeGraphicsSystem::TholdSwapMeta() {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  t.slots.Swap(t.m);
}

// kDeviceCreated (mode != 2) / kDeviceDestroyed on the worker (the recorder idle: recorder_sync, or the worker is
// the recorder): the shadow targets and the kept map are gone. The next hold is hold_invalid, the title redraws at
// its next decision (force). The records in flight keep their verdicts; their positions now name the start of the
// cleared frame.
void Gta4NativeGraphicsSystem::TholdDeviceReset() {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  t.m.MapReset();
  t.slots.DeviceReset();
  t.Publish();
}

// Before PrepareFrameTextures (T2, gta4_quest_thold_sbr): is this part's verdict a hold? (NdShtSwapRule then plans
// no R1 swap, so SH1 T5(b) can drop SB and R1.) Off: a cvar read.
// quest/nfg/n3_cvars.inc: gta4_quest_n3 bit 2 (A1) turns T2 on like gta4_quest_thold_sbr; bit 4 (A2) sets
// thold_night_hold_ on a kNight record (NdShtSwapRule then plans no R1 swap on the night frame either, so A2's hold
// can drop SB and R1 through T5(b)). The latch refuses both bits with gta4_quest_thold 0 or gta4_quest_nd_sh bit 1
// off.
// The night swap is refused (thold_night_noswap_) only on a kNight frame predicted to hold (N3NightSwapPredicted: a
// valid night reference and a previous night frame that held), not on every kNight frame - the first night frame and
// the frames after a refusal keep today's swap instead of turning R1 into a copy. n3_thold_hold_ (any n3 bit): the
// record's kHold verdict, A1's gate denominator (only holds are counted apart).
void Gta4NativeGraphicsSystem::TholdBeforePrepare() {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  thold_sbr_hold_ = false;
  thold_night_hold_ = thold_night_noswap_ = n3_night_swap_refused_ = n3_thold_hold_ = false;
  const uint32_t n3 = n3_bits_.load(std::memory_order_relaxed);
  const bool sbr = REXCVAR_GET(gta4_quest_thold_sbr) || (n3 & quest_n3::kN3A1);
  if (!sbr && !n3) return;
  const quest_thold::Record* r = t.slots.frame.has ? &t.slots.frame.rec : t.m.live ? &t.m.live_rec : nullptr;
  const bool hold = r && r->verdict == uint8_t(quest_thold::Verdict::kHold);
  thold_sbr_hold_ = sbr && hold;
  if (!n3) return;
  n3_thold_hold_ = hold;
  thold_night_hold_ = (n3 & quest_n3::kN3A2) && r && r->verdict == uint8_t(quest_thold::Verdict::kNight);
  thold_night_noswap_ = thold_night_hold_ && N3NightSwapPredicted();
}

// After RecordNativeFrame: a part that was not recorded after all (its record executed in vain).
void Gta4NativeGraphicsSystem::TholdAfterRecord(bool frame_recorded, bool title_present) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  // (non-pipelined: the next frame's record arrives in the cleared slot)
  t.slots.AfterRecord(frame_recorded, t.part_has_rec, title_present, t.m);
  t.part_has_rec = false;
  t.Publish();
}

// RecordNativeFrame, before the block: this part's mode (quest_thold::PartMode, bits 0..1) | kTholdResetOwnMap
// (the first frame without a record after frames with one: the own rule redraws). Off (no state yet): one load.
uint8_t Gta4NativeGraphicsSystem::TholdFrameBegin(bool title_present, uint32_t source_skip) {
  thold_frame_ = false;
  thold_probe_rec_ = false;
  TholdMeta* tp = thold_meta_.load(std::memory_order_acquire);
  if (!tp) [[likely]] return 0;
  TholdMeta& t = *tp;
  t.cvar = REXCVAR_GET(gta4_quest_thold);
  t.probe = REXCVAR_GET(gta4_quest_thold_probe);
  thold_probe_rec_ = (t.probe & quest_thold::kProbeNoData) != 0;
  if (!t.cvar && !t.slots.frame.has && !t.m.live && !t.m.had_records && !t.line_frames) [[likely]] return 0;
  t.neg = REXCVAR_GET(gta4_quest_thold_neg);
  t.verify = REXCVAR_GET(gta4_quest_thold_verify);
  quest_thold::PartIn in;
  in.thold_on = t.cvar != 0;
  in.title_present = title_present;
  in.rec = t.slots.frame.has ? &t.slots.frame.rec : nullptr;
  in.tag_hold = (source_skip & kQuestSourceSkipM28ShadowHold) != 0;
  in.neg = t.neg;
  t.part_has_rec = t.slots.frame.has;
  if (t.slots.frame.has) t.slots.frame.consumed = true;
  t.part = t.m.Begin(in);
  // quest/cpu/cpu_buckets.inc QasRecNote: the part's title frame and its atlas verdict
  QasRecNote(title_present, t.part.mode == quest_thold::PartMode::kExecute ? uint8_t(t.part.verdict) : uint8_t(0));
  thold_frame_ = true;
  return uint8_t(uint8_t(t.part.mode) | (t.part.reset_own_map ? kTholdResetOwnMap : 0u));
}

bool Gta4NativeGraphicsSystem::TholdHoldVerdict() const {
  const TholdMeta* t = thold_meta_.load(std::memory_order_acquire);
  return t && thold_frame_ && t->part.mode == quest_thold::PartMode::kExecute &&
         t->part.verdict == quest_thold::Verdict::kHold;
}

// The block of a part that executes a record: the verdict instead of the rule; S1 / S2-A and P-C1 get the record's
// inputs and clock (S2-A is refused while T-hold runs: ShHeldLatch). A diagnostic frame keeps executing a hold
// that was decided before the categories came on (the title captured no window: there is nothing to draw): counted
// (diag_hold), force; the title stops owning at its next feedback.
void Gta4NativeGraphicsSystem::TholdExecute(bool& quest_skip_shadows, bool& quest_shadows_off,
                                            bool diagnostic_frame) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  if (t.part.mode != quest_thold::PartMode::kExecute) return;  // kPreRecord: draw everything, no rule
  const quest_thold::Record& r = t.m.live_rec;
  const quest_thold::Verdict v = t.part.verdict;
  if (v == quest_thold::Verdict::kHold) quest_skip_shadows = true;
  if (v == quest_thold::Verdict::kNight) quest_shadows_off = true;
  if (diagnostic_frame && v == quest_thold::Verdict::kHold && quest_frame_title_present_) [[unlikely]] {
    t.m.NoteDiagHold();
    t.Publish();
  }
  if (!r.valid_in || (v != quest_thold::Verdict::kHold && v != quest_thold::Verdict::kRedraw)) return;
  const bool redraw = v == quest_thold::Verdict::kRedraw;
  const float position[3] = {r.vi[12], r.vi[13], r.vi[14]};
  const float forward[3] = {r.vi[8], r.vi[9], r.vi[10]};
  if (nd_csh_) [[unlikely]] NdCshNoteCamera(r.vi, r.sun, redraw);
  if (sh_held_on_) (void)ShHeldM12(position, forward, r.sun, redraw, r.t_ns);
}

// After ShHeldFrameBegin: S1's view of the record (held_mark at the record's position, the map serial check). Its
// own counters (s1_serial_bad / s1_serial_skip); force once per incident.
void Gta4NativeGraphicsSystem::TholdShHeld() {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  if (t.part.mode != quest_thold::PartMode::kExecute) return;
  const quest_thold::Record& r = t.m.live_rec;
  const bool hold = t.part.verdict == quest_thold::Verdict::kHold;
  const bool redraw = t.part.verdict == quest_thold::Verdict::kRedraw;
  // (the record in an earlier part: the whole part is after its position)
  const size_t mark = t.part_has_rec ? size_t(t.slots.frame.mark) : 0;
  const auto s1 = quest_shh::TholdS1(ShHeldThold(hold, redraw, r.redraw_serial, mark));
  t.m.NoteS1(s1 == quest_shh::TholdS1::kBad, s1 == quest_shh::TholdS1::kSkip, sh_held_->held == 2);
}

// A shadow-window command in the recorder's loop of a T-hold part (draws: the window seen; on a hold frame
// hold_leak / hold_replay / hold_late / hold_pre_mark / hold_leak_amb, quest_thold::RecMachine::NoteWindowCmd).
void Gta4NativeGraphicsSystem::TholdNoteShadowCmd(const NativeCommand& command, size_t index, bool draw) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  quest_thold::WindowCmd c;
  c.kind = draw ? quest_m28c::kDraw : command.type == CommandType::kClear ? quest_m28c::kClear : quest_m28c::kResolve;
  if (command.type == CommandType::kDrawIndexedPrimitive &&
      command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand d{};
    std::memcpy(&d, command.bytes.data(), sizeof(d));
    c.dip = true;
    c.replay = (d.origin_flags & kDrawCommandOriginCachedReplay) != 0;
  }
  c.before_mark = t.part_has_rec && index < size_t(t.slots.frame.mark);
  t.m.NoteWindowCmd(c);
}

// NdShtEndFrame of a T-hold part: SH1's seed by the record and the tail's SB / R1.
void Gta4NativeGraphicsSystem::TholdNoteTail(bool sb_recorded, bool r1_recorded, bool r1_copy, uint32_t seed) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  if (t.part.mode != quest_thold::PartMode::kExecute) return;
  t.m.NoteTail(t.part.verdict == quest_thold::Verdict::kHold, sb_recorded, r1_recorded, r1_copy, seed);
}

// P-T0 bit 1 (recorder): today's block, why it had no data (frame env / the latest env it falls back to).
void Gta4NativeGraphicsSystem::TholdPt0Note(const EnvironmentalDataV2* frame_env) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  std::shared_ptr<const EnvironmentalDataV2> latest;
  {
    std::lock_guard lock(quest_environment_mutex_);
    latest = quest_environment_latest_;
  }
  quest_thold::Pt0RecNote(t.pt0, frame_env != nullptr, frame_env ? frame_env->valid_fields : 0,
                          frame_env ? frame_env->source_sequence : 0, latest != nullptr,
                          latest ? latest->valid_fields : 0, latest ? latest->source_sequence : 0);
  if (t.pt0.frames >= quest_m28c::kLineFrames) {
    QcpuLogLines({quest_thold::Pt0RecLine(++t.pt0_window, t.pt0)});
    t.pt0 = {};
  }
}

// The end of a T-hold part (a scope exit after the block: runs after the loop and SH1's frame end).
void Gta4NativeGraphicsSystem::TholdFrameEnd(bool title_present, const EnvironmentalDataV2* frame_env, uint32_t tag) {
  TholdMeta& t = *thold_meta_.load(std::memory_order_acquire);
  if (!thold_frame_) return;
  thold_frame_ = false;
  if (title_present && t.part.mode == quest_thold::PartMode::kExecute && thold_sbr_hold_) ++t.m.st.sbr_frames;
  constexpr uint64_t kNeeded = EnvironmentalFieldBit(EnvironmentalField::kSunDirection) |
                               EnvironmentalFieldBit(EnvironmentalField::kViewInverseMatrix);
  quest_thold::RecMachine::EndIn in;
  in.title_present = title_present;
  in.thold_on = t.cvar != 0;
  in.tag_hold = (tag & kQuestSourceSkipM28ShadowHold) != 0;
  in.verify_on = t.verify != 0;
  in.neg = t.neg;
  in.env_valid = frame_env && (frame_env->valid_fields & kNeeded) == kNeeded;
  if (in.env_valid) {
    in.env_vi = frame_env->view_inverse_matrix.data();
    in.env_sun = frame_env->sun_direction.data();
    in.env_now_ns = TholdNowNs();
  }
  // O-HOLD: SH1's remembered 13 / 15 and their write counters (SH1 active with a remembered chain)
  if (nd_sht_ && nd_sht_->active && nd_sht_->rem_t13_gen && nd_sht_->rem_t15_gen) {
    in.facts.t13 = nd_sht_->rem_t13_gen;
    in.facts.t15 = nd_sht_->rem_t15_gen;
    in.facts.w13 = nd_sht_->t13_writes;
    in.facts.w15f = nd_sht_->t15_foreign;
    in.facts.valid = true;
  }
  t.m.End(in);
  t.Publish();
  if (t.m.killed && !t.killed.load(std::memory_order_relaxed)) {
    t.killed.store(1, std::memory_order_relaxed);
    QcpuLogLines({"m28-thold fuse: 3 faults within 600 frames, the title stops owning the shadow hold for the session"});
  }
  // (switched off with records gone: the partial window's line now)
  const bool last = !t.cvar && !t.m.live && !t.m.had_records;
  if (title_present && (++t.line_frames >= quest_m28c::kLineFrames || last)) {
    QcpuLogLines({quest_thold::RecLine(++t.window, t.cvar, t.m)});
    t.m.st = {};
    t.line_frames = 0;
  }
}
