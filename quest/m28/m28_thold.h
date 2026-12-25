// T-hold: the title owns the sun-shadow hold decision. Pure logic, standard library only (host test
// quest/m28/tests/m28_thold_tests.cpp, run_m28_thold_tests.sh). Included at global scope (the test,
// gta4_native_hooks.cpp) and inside namespace rex::graphics::gta4_native (graphics_system.cpp through
// quest/m28/m28_thold.inc); every function is inline.
//
// The parts:
//   Record    the decision record the title sends once per title frame (command kQuestShadowDecision, op 1; the
//             bytes ride in QuestShadowDecisionCommand::record). The worker keeps it in the frame's metadata (it never
//             enters the recorder's command loop); the recorder executes the verdict and checks the invariants.
//   Feedback  the synchronous reply of ExecuteTitleCommand(kQuestShadowDecision, op 2), once per title Present while
//             any T-hold switch is on: the switches, the parameters, the diagnostic / kill state and the recorder's
//             force serial (the only channel renderer -> title: GS and H are different .so files).
//   Owner     the title's state (state, serials) and Decide(): one exact decision per frame.
//   Mirror    the recorder's verify (gta4_quest_thold_verify): Decide's the earlier version replayed on the record's inputs.
//   RecMachine the recorder's per-part / per-title-frame bookkeeping: flush parts before the record, the live verdict
//             of a frame's later parts, the counters, force and the session fuse.
//   Pt0*      P-T0 probe counters (gta4_quest_thold_probe), PhaseCensus (C0a / C0c, gta4_quest_thold_phase 1).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>

#include "m28/m28_ceiling.h"

namespace quest_thold {

// ---- switches ---------------------------------------------------------------------------------------------------
// gta4_quest_thold_neg (design section 7): negative controls.
enum Neg : uint32_t {
  kNegOff = 0,
  kNegNoRecord = 1,     // N1: the title drops, sends neither the record nor the tag
  kNegNoDrop = 2,       // N2: record + tag hold, nothing dropped (hold_leak must fire)
  kNegInvert = 3,       // N3: the record's verdict inverted on every 2nd hold / redraw decision (drops + tag real)
  kNegT3Filter = 4,     // N4 (unused: T3 has no title-side filter of its own, see 7 / 8)
  kNegForce = 5,        // N5: the recorder raises force every kNegForceFrames title frames
  kNegIgnoreForce = 6,  // N6: the title ignores force (the recorder raises it as in N5; hold_after_force must fire)
  kNegT3Audit = 7,      // N7 (T3 O-T3a, title only; quest_t3::kNegAudit): the first audited span's W from the begin
                        // hook's entry (audit_bad / neg_hit must fire, the T3 kill suppressed)
  kNegT3Leak = 8,       // N8 (T3 O-T3b, title only; quest_t3::kNegLeak): every 8th T3 hold frame the last cascade's
                        // end callback is not run (post_R ns must drop), at most quest_t3::kNegLeakMax frames
  kNegT3Inject = 9,     // N9 (T3 fail-safes, title only; quest_t3::kNegInject): every 8th T3 skip cascade alternately
                        // a record header id (hdr_bad) or a hop's expected landing (land_bad) corrupted in T3's copy
                        // only (the guest stream is never touched wrongly); the T3 kill suppressed for those faults
};
inline constexpr uint32_t kNegForceFrames = 300;
// gta4_quest_thold_probe bits (P-T0).
inline constexpr uint32_t kProbeNoData = 1, kProbeSeq = 2, kProbeViewport = 4;

// ---- the title's frame state (design 2.2) ---------------------------------------------------------------------
enum class FrameState : uint8_t { kOff = 0, kUndecided = 1, kHold = 2, kRedraw = 3, kNight = 4, kNotOwned = 5 };

enum class Verdict : uint8_t { kNone = 0, kHold = 1, kRedraw = 2, kNight = 3, kNoData = 4, kNotOwned = 5 };
enum Reason : uint8_t {
  kReasonM12 = 0,
  kReasonForce = 1,      // a new force serial: redraw (the map is dropped first)
  kReasonM12Off = 2,     // not owned: gta4_quest_shadow_update != 1 or gta4_native_shadow_interval != 1
  kReasonDiag = 3,       // not owned: diagnostic categories on (the recorder's diagnostic frames)
  kReasonKilled = 4,     // not owned: the session fuse tripped
  kReasonFeedback = 5,   // not owned: the feedback query failed
  kReasons = 6,
};
enum Flag : uint8_t {
  kFlagLate = 1,          // decided at the Present (no shadow command reached the title's hooks this frame)
  kFlagInverted = 2,      // N3: verdict inverted against the real one (drops / tag)
  kFlagNoDrop = 4,        // N2: nothing dropped
  kFlagForce = 8,         // this decision honoured a new force serial (the map was dropped before M12Decide)
  kFlagForceIgnored = 16, // N6: a pending force was ignored
  kFlagFresh = 32,        // the owner's state was reset before this decision (switch on / ownership regained)
  kFlagDrive = 64,        // The rule was in drive mode (quest_m28c::M12Drive::active)
  kFlagDriveCap = 128,    // ... and held where today's rule redraws (M12Drive::capped)
};
enum InputSrc : uint8_t { kSrcNone = 0, kSrcPostfx = 1 };

inline constexpr uint32_t kRecordMagic = 0x54484C31u;    // 'THL1'
inline constexpr uint32_t kFeedbackMagic = 0x54484642u;  // 'THFB'
inline constexpr uint32_t kOpRecord = 1, kOpFeedback = 2;

// ---- the record (fixed layout: both .so files memcpy it) ------------------------------------------------------
struct Record {
  uint32_t magic = kRecordMagic;
  uint8_t verdict = 0, reason = 0, src = 0, flags = 0;
  uint32_t decision_serial = 0;  // +1 per decision of one owner epoch (verify resyncs on a gap)
  uint32_t redraw_serial = 0;    // the map this frame draws (redraw) or keeps (hold)
  uint32_t force_seen = 0;       // the newest force serial the title had received
  uint32_t force_applied = 0;    // the force serial it last honoured
  uint32_t owner_epoch = 0;      // +1 when the owner's state resets
  uint32_t max_ms = 100;
  int64_t t_ns = 0;              // steady clock at the decision (the age)
  double move_m = 0.25, turn_deg = 1.0, sun_deg = 0.25, night_sun_z = -0.05;
  float vi[16] = {};             // row-major view inverse of the input env (I0: the last complete postfx env)
  float sun[4] = {};
  uint64_t env_seq = 0;          // its source_sequence
  uint8_t adaptive = 1, neg = 0, valid_in = 0;
  uint8_t cross_prev = 0;        // shadow commands of other threads the title saw in the previous frame (<= 255; the
                                 // recorder's deferred hold_leak verdict of that frame)
  uint32_t pre_shadow_cmds = 0;  // draws / clears / resolves the title tested before the decision this frame
  // Issue 5 drive cap (quest_m28c::M12DriveApply; the verify replays it): 0 = off. The size stays 176 bytes (the
  // command is at its 192-byte inline cap): the interval is 16 bits (cvar range 0..16), the S1 bit
  // (M12Params::drive_held) and the decision's drive bits (kDriveBit*) take the other two bytes.
  uint16_t drive_interval = 0;
  uint8_t drive_held = 0;
  uint8_t drive_bits = 0;
  float drive_mps = 6.0f;
};
// Record::drive_bits (outputs of the decision, information + the verify's resync)
enum DriveBit : uint8_t {
  kDriveBitDup = 1,      // the env was not newer than the previous speed sample's (quest_m28c::M12Drive::dup)
  kDriveBitBlocked = 2,  // drive_interval > 0 without S1: the cap is off (M12Drive::blocked)
  // gta4_quest_sun_stagger, gta4_sun_stagger.inc: the title dropped the map before M12Decide because the consumer
  // basis slot (+16..+191) differs from the one the kept atlas was drawn with (as kFlagForce; the verify replays
  // it). An input of the decision, not an output.
  kDriveBitSst = 4,
};
static_assert(sizeof(Record) == 176, "Record layout (QuestShadowDecisionCommand::record)");
static_assert(std::is_trivially_copyable_v<Record>);

struct Feedback {
  uint32_t magic = kFeedbackMagic;
  uint32_t thold = 0, probe = 0, verify = 0, neg = 0, sbr = 0, phase = 0;
  uint32_t m12_on = 0;   // gta4_quest_shadow_update == 1 && gta4_native_shadow_interval == 1
  uint32_t diag = 0;     // the recorder's diagnostic categories are on (ShouldCaptureDiagnosticFrame may fire)
  uint32_t killed = 0;   // the session fuse tripped
  uint32_t force_serial = 0, map_serial = 0;
  uint32_t max_ms = 100, adaptive = 1;
  double move_m = 0.25, turn_deg = 1.0, sun_deg = 0.25, night_sun_z = -0.05;
  // gta4_quest_shadow_drive_interval / _mps; drive_held = gta4_quest_shadow_held == 2 (S1 substitutes; the 96 bytes are
  // full: the interval is 16 bits)
  uint16_t drive_interval = 0;
  uint8_t drive_held = 0;
  uint8_t drive_pad = 0;
  float drive_mps = 6.0f;
};
static_assert(sizeof(Feedback) <= 96, "Feedback fits QuestShadowFeedbackResult");
static_assert(std::is_trivially_copyable_v<Feedback>);

inline quest_m28c::M12Params ParamsOf(const Record& r) {
  quest_m28c::M12Params p;
  p.adaptive = r.adaptive != 0;
  p.move_m = r.move_m;
  p.turn_deg = r.turn_deg;
  p.sun_deg = r.sun_deg;
  p.max_ms = r.max_ms;
  p.night_sun_z = r.night_sun_z;
  p.drive_interval = r.drive_interval;
  p.drive_mps = r.drive_mps;
  p.drive_held = r.drive_held != 0;
  return p;
}
// (the env sequence travels with the inputs, so the verify replays the drive cap's dedupe)
inline quest_m28c::M12Inputs InputsOf(const Record& r) {
  return quest_m28c::M12InputsFrom(r.valid_in != 0, r.vi, r.sun, r.env_seq);
}
inline Verdict VerdictOf(quest_m28c::M12 m) {
  switch (m) {
    case quest_m28c::M12::kRedraw: return Verdict::kRedraw;
    case quest_m28c::M12::kHold: return Verdict::kHold;
    case quest_m28c::M12::kNight: return Verdict::kNight;
    case quest_m28c::M12::kNoData: return Verdict::kNoData;
  }
  return Verdict::kNoData;
}
inline const char* VerdictName(uint8_t v) {
  static const char* names[] = {"none", "hold", "redraw", "night", "nodata", "notowned"};
  return v < 6 ? names[v] : "?";
}

// ---- the title (design 2.1 - 2.3, 2.6) --------------------------------------------------------------------------
struct Owner {
  quest_m28c::M12State m12;
  uint32_t decision_serial = 0, redraw_serial = 0, force_applied = 0, owner_epoch = 0;
  bool fresh = true;        // the next owned decision starts a new epoch
  uint32_t invert_tick = 0; // N3: every 2nd hold / redraw decision
};
struct DecideIn {
  bool owned = false;
  uint8_t not_owned_reason = kReasonM12Off;
  bool env_valid = false;  // the input env has the sun direction and the view inverse
  const float* vi = nullptr;
  const float* sun = nullptr;
  uint64_t env_seq = 0;
  int64_t now_ns = 0;
  bool late = false;
  uint32_t force_serial = 0;
  uint32_t neg = 0;
  uint32_t pre_shadow_cmds = 0;
  uint32_t cross_prev = 0;  // shadow commands of other threads in the previous frame (Record::cross_prev)
  quest_m28c::M12Params params;
  // The kept atlas was drawn with another basis than this frame's consumer slot: the map is dropped first (a redraw
  // unless night / no data), the record carries kDriveBitSst
  bool sst_redraw = false;
};
struct Decision {
  Record rec;
  FrameState drop = FrameState::kRedraw;  // what the hooks do for the rest of the frame (hold / night drop)
  bool tag_hold = false;                  // PresentCommand bit 3 (kQuestSourceSkipM28ShadowHold)
  bool submit = true;                     // the record is sent (N1: not)
};
inline Decision Decide(Owner& o, const DecideIn& in) {
  Decision d;
  Record& r = d.rec;
  r.t_ns = in.now_ns;
  r.neg = uint8_t(in.neg);
  r.adaptive = in.params.adaptive ? 1 : 0;
  r.move_m = in.params.move_m;
  r.turn_deg = in.params.turn_deg;
  r.sun_deg = in.params.sun_deg;
  r.night_sun_z = in.params.night_sun_z;
  r.max_ms = in.params.max_ms;
  // The drive cap's parameters travel as the record carries them (mps as a float), so the verify replays exactly
  // the rule the title ran
  r.drive_interval = uint16_t(std::min<uint32_t>(in.params.drive_interval, 0xFFFFu));
  r.drive_mps = float(in.params.drive_mps);
  r.drive_held = in.params.drive_held ? 1 : 0;
  quest_m28c::M12Params params = in.params;
  params.drive_interval = r.drive_interval;
  params.drive_mps = double(r.drive_mps);
  r.pre_shadow_cmds = in.pre_shadow_cmds;
  r.cross_prev = uint8_t(std::min<uint32_t>(in.cross_prev, 255));
  r.force_seen = in.force_serial;
  if (in.late) r.flags |= kFlagLate;
  d.submit = in.neg != kNegNoRecord;
  if (!in.owned) {
    // not owned: the recorder decides by its own rule; the owner starts over when it owns again (a redraw)
    o.m12.have_map = false;
    o.fresh = true;
    r.verdict = uint8_t(Verdict::kNotOwned);
    r.reason = in.not_owned_reason;
    r.redraw_serial = o.redraw_serial;
    r.force_applied = o.force_applied;
    r.owner_epoch = o.owner_epoch;
    d.drop = FrameState::kNotOwned;
    return d;
  }
  if (o.fresh) {
    o.fresh = false;
    ++o.owner_epoch;
    o.decision_serial = 0;
    o.m12 = {};
    r.flags |= kFlagFresh;
  }
  r.decision_serial = ++o.decision_serial;
  r.owner_epoch = o.owner_epoch;
  if (in.env_valid) {
    std::memcpy(r.vi, in.vi, sizeof(r.vi));
    std::memcpy(r.sun, in.sun, sizeof(r.sun));
    r.valid_in = 1;
    r.src = kSrcPostfx;
    r.env_seq = in.env_seq;
  }
  const bool force = in.force_serial != o.force_applied;
  bool honour = false;
  if (force) {
    if (in.neg == kNegIgnoreForce) {
      r.flags |= kFlagForceIgnored;
    } else {
      honour = true;
      o.m12.have_map = false;  // the kept map is older than the rule thinks: redraw (or night / no data)
      r.flags |= kFlagForce;
    }
  }
  if (in.sst_redraw) {
    o.m12.have_map = false;
    r.drive_bits |= kDriveBitSst;
  }
  const quest_m28c::M12 m = quest_m28c::M12Decide(o.m12, InputsOf(r), params, in.now_ns);
  Verdict v = VerdictOf(m);
  if (m == quest_m28c::M12::kHold || m == quest_m28c::M12::kRedraw) {  // (night / no data reset the drive state)
    if (o.m12.drive.active) r.flags |= kFlagDrive;
    if (o.m12.drive.capped) r.flags |= kFlagDriveCap;
    if (o.m12.drive.dup) r.drive_bits |= kDriveBitDup;
    if (o.m12.drive.blocked) r.drive_bits |= kDriveBitBlocked;
  }
  if (honour) o.force_applied = in.force_serial;  // (night / no data honour it too: no map is kept)
  r.force_applied = o.force_applied;
  r.reason = honour && v == Verdict::kRedraw ? kReasonForce : kReasonM12;
  if (v == Verdict::kRedraw) ++o.redraw_serial;
  r.redraw_serial = o.redraw_serial;
  d.drop = v == Verdict::kHold ? FrameState::kHold : v == Verdict::kNight ? FrameState::kNight : FrameState::kRedraw;
  d.tag_hold = v == Verdict::kHold;
  if (in.neg == kNegNoDrop && (v == Verdict::kHold || v == Verdict::kNight)) {
    d.drop = FrameState::kRedraw;
    r.flags |= kFlagNoDrop;
  }
  if (in.neg == kNegInvert && (v == Verdict::kHold || v == Verdict::kRedraw) && (o.invert_tick++ & 1u)) {
    v = v == Verdict::kHold ? Verdict::kRedraw : Verdict::kHold;
    r.flags |= kFlagInverted;
  }
  r.verdict = uint8_t(v);
  if (!d.submit) d.tag_hold = false;  // N1: neither record nor tag
  return d;
}

// The title's drop of one command (Present thread, after the decision): hold = the recorder's window rule
// (quest_m28c::TitleDrop); night = the shadow draws only (the recorder's shadows_off keeps clears / resolves).
inline bool DropFor(FrameState s, quest_m28c::TitleWindow& w, quest_m28c::Kind kind, bool shadow_targets) {
  if (s == FrameState::kHold) return quest_m28c::TitleDrop(w, kind, shadow_targets);
  if (s == FrameState::kNight) return kind == quest_m28c::kDraw && shadow_targets;
  return false;
}

// ---- the recorder's verify (gta4_quest_thold_verify) ---------------------------------------------------------
struct Mirror {
  quest_m28c::M12State m12;
  uint32_t epoch = 0, serial = 0;
  bool synced = false;
};
enum class Verify : uint8_t { kSkip, kOk, kBad };
inline Verify VerifyRecord(Mirror& m, const Record& r) {
  if (r.verdict == uint8_t(Verdict::kNotOwned) || r.verdict == uint8_t(Verdict::kNone)) {
    m.synced = false;
    return Verify::kSkip;
  }
  const bool continuous =
      m.synced && r.owner_epoch == m.epoch && r.decision_serial == m.serial + 1 && !(r.flags & kFlagFresh);
  m.epoch = r.owner_epoch;
  m.serial = r.decision_serial;
  quest_m28c::M12State s = (r.flags & kFlagFresh) ? quest_m28c::M12State{} : m.m12;
  if (r.flags & kFlagForce) s.have_map = false;
  if (r.drive_bits & kDriveBitSst) s.have_map = false;
  const Verdict expect = VerdictOf(quest_m28c::M12Decide(s, InputsOf(r), ParamsOf(r), r.t_ns));
  if (continuous || (r.flags & kFlagFresh)) {
    m.m12 = s;
    m.synced = true;
    return expect == Verdict(r.verdict) ? Verify::kOk : Verify::kBad;
  }
  // after a gap the state is known again once the record determines it: a redraw sets last_* and the age from its
  // own inputs, night / no data drop the map
  // (a redraw on a repeated env did not move the speed sample: its previous sample is unknown, so such a record
  // does not resync; the next redraw on a newer env does)
  if (r.verdict == uint8_t(Verdict::kRedraw) && !(r.flags & kFlagInverted) && !(r.drive_bits & kDriveBitDup)) {
    quest_m28c::M12State t;
    const quest_m28c::M12Inputs in = InputsOf(r);
    t.last_position = in.position;
    t.last_forward = in.forward;
    t.last_sun = in.sun;
    t.last_render_ns = r.t_ns;
    t.have_map = true;
    // The drive state a redraw leaves (M12DriveApply's sample, frames 0)
    t.drive.prev_position = in.position;
    t.drive.prev_ns = r.t_ns;
    t.drive.have_prev = true;
    // (the sample's env sequence and the hysteresis state the redraw left)
    t.drive.prev_seq = r.env_seq;
    t.drive.active = (r.flags & kFlagDrive) != 0;
    m.m12 = t;
    m.synced = true;
  } else if (r.verdict == uint8_t(Verdict::kNight) || r.verdict == uint8_t(Verdict::kNoData)) {
    m.m12 = {};
    m.synced = true;
  } else {
    m.synced = false;
  }
  return Verify::kSkip;
}

// ---- the recorder's bookkeeping -----------------------------------------------------------------------------------
// Faults (the session fuse, design R8 as RDR1 SunStagger: kFuseLimit faults in kFuseFrames title frames switch the
// title off for the session). Only unambiguous evidence is a fault:
//   hold_invalid  a hold whose map is not there: no executed redraw since the state was reset (night, not owned, a
//                 device reset), or 13 / 15 recreated since the last executed redraw (their generations changed);
//                 at most one fault per incident (none while a raised force is pending);
//   hold_leak     a non-replayed DIP of the shadow window reached the recorder on a hold frame after the record's
//                 position (the title should have dropped it). The verdict waits for the next record: when the title
//                 saw shadow commands of other threads in that frame (Record::cross_prev) the leak is hold_cross
//                 (information: those are neither decided nor dropped, design 2.2), else a fault.
// Not faults (information): window commands of a late hold (all replays: nothing reached the hooks), commands before
// the record's position, DIP replays (hold_replay), DP / UP / clear / resolve that cannot be told from replays
// (hold_leak_amb by kind; the gate bounds the share of hold frames with any, hold_amb_frames). Faults are suppressed
// while the faulting frame's record carries a negative control (kill_suppressed; the record's neg, not the cvar).
inline constexpr uint32_t kFuseLimit = 3, kFuseFrames = 600;
// no_record grace after the recorder sees the switch go on: the title latches gta4_quest_thold at most 8 presents
// later (registry, every 8th Present while off) and runs ~3 frames ahead of the recorder.
inline constexpr uint32_t kGraceFrames = 16;

struct RecStats {
  uint64_t frames = 0, rec = 0, hold = 0, redraw = 0, night = 0, nodata = 0, notowned = 0;
  uint64_t late = 0, late_parts = 0, pre_parts = 0, no_record = 0, tag_mismatch = 0;
  uint64_t verify_ok = 0, verify_bad = 0, verify_skip = 0;
  uint64_t hold_leak = 0, hold_leak_frames = 0, hold_replay = 0, hold_invalid = 0, hold_recreated = 0;
  std::array<uint64_t, quest_m28c::kKinds> hold_leak_amb{};  // DP / UP (draw), clear, resolve on hold frames
  uint64_t hold_amb_frames = 0, hold_late = 0, hold_pre_mark = 0, hold_cross = 0;
  uint64_t redraw_no_window = 0, late_no_window = 0, serial_bad = 0, hold_after_force = 0, force_flag_ignored = 0;
  uint64_t s1_serial_bad = 0, s1_serial_skip = 0;
  uint64_t force = 0, force_lat_n = 0, force_lat_sum = 0, force_lat_max = 0;
  uint64_t agree_env = 0, env_eval = 0, lag_moved = 0, lag_n = 0;
  double lag_sum_m = 0;
  uint64_t src_postfx = 0, rec_lost = 0, rec_unrecorded = 0, rec_overwritten = 0, faults = 0, kill_suppressed = 0;
  uint64_t ohold_ok = 0, ohold_bad = 0, ohold_skip = 0, redraw_win_draws = 0, sbr_frames = 0;
  uint64_t device_resets = 0, diag_hold = 0;
  // SH1's tail on T-hold parts (NdShtEndFrame): the seed by the record, SB / R1 on hold frames (T2, B10)
  uint64_t tail_frames = 0, tail_hold = 0, seeded = 0, seed_miss = 0, sb_rec_hold = 0, r1_rec_hold = 0, r1_copy = 0;
};

// One recorded part: what the block does.
enum class PartMode : uint8_t {
  kOwnRule = 0,    // today's rule (no record, the title does not own, or T-hold off)
  kExecute = 1,    // the record's verdict (this part's record or the live one of an earlier part)
  kPreRecord = 2,  // a flush part before the record of an owning title: no rule, have_map / last_* untouched, draw all
};
struct PartIn {
  bool thold_on = false;       // gta4_quest_thold != 0 (the recorder's read)
  bool title_present = true;   // a title Present (not a texture lock's flush present)
  const Record* rec = nullptr; // this part's record (the worker's metadata)
  bool tag_hold = false;       // PresentCommand bit 3 (title presents)
  uint32_t neg = 0;
};
struct PartOut {
  PartMode mode = PartMode::kOwnRule;
  Verdict verdict = Verdict::kNone;
  bool reset_own_map = false;  // first frame without a record after frames with one: the own rule redraws
};
// O-HOLD: SH1's remembered 13 / 15 (texture generations: they change only when the texture is recreated) and two
// write counters that never reset: 13 rewritten (a recorded R0 or a foreign write) and 15 written by anything but
// the chain's own R1 (foreign writes). After the last executed redraw with its window against a hold
// frame: generations differ = the map was recreated (hold_invalid + force), a counter moved = the kept atlas was
// overwritten (ohold_bad + force). The chain's R1 on a hold frame (15 = SB(13), 13 untouched) is O-SB's to check.
struct MapFacts {
  uint64_t t13 = 0, t15 = 0, w13 = 0, w15f = 0;
  bool valid = false;
};
inline bool SameImages(const MapFacts& a, const MapFacts& b) { return a.t13 == b.t13 && a.t15 == b.t15; }
inline bool SameWrites(const MapFacts& a, const MapFacts& b) { return a.w13 == b.w13 && a.w15f == b.w15f; }
// One shadow-window command of a T-hold part as the recorder's loop saw it.
struct WindowCmd {
  quest_m28c::Kind kind = quest_m28c::kDraw;
  bool dip = false;          // a DrawIndexedPrimitive (the only command that carries the replay origin flag)
  bool replay = false;       // its kDrawCommandOriginCachedReplay flag
  bool before_mark = false;  // in the record's part, before the record's position (the title had not decided yet)
};
struct RecMachine {
  // across the parts of one title frame
  bool live = false;
  Record live_rec;
  bool part_has_rec = false;
  uint32_t parts_before = 0;    // flush parts of this title frame before the title part
  uint32_t pre_record_parts = 0;
  bool window = false;          // a shadow-window draw in any part of this title frame
  uint32_t leak = 0, leak_replay = 0, leak_late = 0, leak_pre = 0, win_draws = 0;
  std::array<uint32_t, quest_m28c::kKinds> leak_amb{};
  // across title frames
  bool had_records = false;     // the previous title frame had an owned record
  bool map_drawn = false;       // an executed redraw since the state was reset (night, not owned, device reset)
  uint32_t map_serial = 0;
  bool map_serial_valid = false;
  MapFacts map_facts;           // O-HOLD: SH1's 13 / 15 after the last executed redraw with its window
  uint32_t force_serial = 0;    // raised by the recorder (the feedback reply carries it)
  uint32_t force_pending_serial = 0;
  uint64_t force_raise_frame = 0;
  bool force_pending = false;   // raised, no redraw honouring it executed yet
  bool leak_pending = false;    // a hold frame's DIP leaks wait for the next record's cross_prev
  uint8_t leak_pending_neg = 0;
  uint64_t title_frames = 0, neg_tick = 0, on_streak = 0;
  std::array<uint64_t, kFuseLimit> fault_frames{};  // the frames of the last faults (ring)
  uint32_t fault_next = 0;
  bool killed = false;
  Mirror mirror;
  quest_m28c::M12State env_m12;  // agree_env: today's rule on this frame's env (count only)
  RecStats st;

  // Always raises (N5 / N6 and explicit tests).
  void Raise() {
    ++force_serial;
    ++st.force;
    force_raise_frame = title_frames;
    force_pending_serial = force_serial;
    force_pending = true;
  }
  // An incident: raises unless a raised force is still pending (its redraw resolves this one too; one force and one
  // fault per incident).
  void RaiseIncident() {
    if (!force_pending) Raise();
  }
  void Fault(uint32_t neg) {
    ++st.faults;
    if (neg) {
      ++st.kill_suppressed;
      return;
    }
    fault_frames[fault_next++ % kFuseLimit] = title_frames;
    if (fault_next >= kFuseLimit) {
      const uint64_t oldest = fault_frames[fault_next % kFuseLimit];
      if (title_frames - oldest < kFuseFrames) killed = true;
    }
  }
  // The map is gone (a device reset: 13 / 15 / d0 recreated): the next hold is hold_invalid, the title redraws.
  void MapReset() {
    map_drawn = false;
    map_serial_valid = false;
    map_facts.valid = false;
    ++st.device_resets;
    RaiseIncident();
  }
  PartOut Begin(const PartIn& in) {
    PartOut out;
    part_has_rec = in.rec != nullptr;
    if (in.rec) {
      live = true;
      live_rec = *in.rec;
    }
    if (live) {
      out.mode = PartMode::kExecute;
      out.verdict = Verdict(live_rec.verdict);
      if (out.verdict == Verdict::kNotOwned) out.mode = PartMode::kOwnRule;
    } else if (in.thold_on && !in.title_present && had_records) {
      // (only while the title owns: after not-owned frames the record comes at the Present and the flush parts keep
      // the own rule, as base)
      out.mode = PartMode::kPreRecord;
      ++pre_record_parts;
    }
    if (in.title_present && out.mode == PartMode::kOwnRule && had_records) out.reset_own_map = true;
    return out;
  }
  // A shadow-window command that reached the recorder's loop in this part (draws open / keep the window; clears and
  // resolves inside it or into the shadow targets).
  void NoteWindowCmd(const WindowCmd& c) {
    if (c.kind == quest_m28c::kDraw) {
      window = true;
      ++win_draws;
    }
    if (!live || live_rec.verdict != uint8_t(Verdict::kHold)) return;
    if (live_rec.flags & kFlagLate) ++leak_late;              // nothing reached the hooks: replays
    else if (c.before_mark) ++leak_pre;                       // before the decision
    else if (c.dip && c.replay) ++leak_replay;
    else if (c.dip) ++leak;
    else ++leak_amb[c.kind];
  }
  void NoteWindowDraw(bool replay) {  // (the host test's shorthand: a non-late DIP after the record)
    WindowCmd c;
    c.dip = true;
    c.replay = replay;
    NoteWindowCmd(c);
  }
  // The end of a recorded part. Title present: the frame's counters; returns true when force was raised.
  struct EndIn {
    bool title_present = true;
    bool thold_on = false;
    bool tag_hold = false;
    bool verify_on = false;
    uint32_t neg = 0;             // the cvar (N5 / N6 raise force: the recorder's side of the control)
    bool env_valid = false;       // this frame's own env (agree_env, lag)
    const float* env_vi = nullptr;
    const float* env_sun = nullptr;
    int64_t env_now_ns = 0;
    MapFacts facts;               // O-HOLD: SH1's 13 / 15 at this frame's end (valid: SH1 active with a chain)
  };
  bool End(const EndIn& in) {
    if (!in.title_present) {
      ++parts_before;
      return false;
    }
    const uint64_t raised_before = st.force;
    ++title_frames;
    ++st.frames;
    const bool has = live;
    const Record r = live_rec;
    // the previous hold frame's DIP leaks: the title's cross-thread count of that frame rides in this record
    if (leak_pending) {
      leak_pending = false;
      if (has && r.cross_prev) ++st.hold_cross;
      else Fault(leak_pending_neg);
    }
    on_streak = in.thold_on ? on_streak + 1 : 0;
    if (in.thold_on && !has && on_streak > kGraceFrames) ++st.no_record;
    if (has) {
      ++st.rec;
      const Verdict v = Verdict(r.verdict);
      switch (v) {
        case Verdict::kHold: ++st.hold; break;
        case Verdict::kRedraw: ++st.redraw; break;
        case Verdict::kNight: ++st.night; break;
        case Verdict::kNoData: ++st.nodata; break;
        default: ++st.notowned; break;
      }
      if (r.src == kSrcPostfx) ++st.src_postfx;
      if (r.flags & kFlagLate) {
        ++st.late;
        if (parts_before) ++st.late_parts;
      }
      if (v != Verdict::kNotOwned && (v == Verdict::kHold) != in.tag_hold) ++st.tag_mismatch;
      if (in.verify_on) {
        const Verify res = VerifyRecord(mirror, r);
        (res == Verify::kOk ? st.verify_ok : res == Verify::kBad ? st.verify_bad : st.verify_skip) += 1;
      }
      if (v == Verdict::kHold) {
        // the recorder's own view: the title had seen the raised serial and still holds, while no redraw honouring
        // it was executed (N6, or a title that marks force applied without dropping its map)
        if (force_pending && r.force_seen >= force_pending_serial) ++st.hold_after_force;
        if (r.flags & kFlagForceIgnored) ++st.force_flag_ignored;
        if (leak) {
          st.hold_leak += leak;
          ++st.hold_leak_frames;
          leak_pending = true;
          leak_pending_neg = r.neg;
        }
        st.hold_replay += leak_replay;
        st.hold_late += leak_late;
        st.hold_pre_mark += leak_pre;
        bool amb = false;
        for (uint32_t k = 0; k < quest_m28c::kKinds; ++k) {
          st.hold_leak_amb[k] += leak_amb[k];
          amb = amb || leak_amb[k];
        }
        if (amb) ++st.hold_amb_frames;
        bool invalid = !map_drawn;
        if (!invalid && map_facts.valid && in.facts.valid && !SameImages(map_facts, in.facts)) {
          invalid = true;  // 13 / 15 recreated since the redraw (a device reset the worker did not see, a realloc)
          ++st.hold_recreated;
        }
        if (invalid) {
          ++st.hold_invalid;
          if (!force_pending) Fault(r.neg);  // (one per incident)
          RaiseIncident();
        } else if (map_serial_valid && r.redraw_serial != map_serial) {
          ++st.serial_bad;
          RaiseIncident();
        }
        if (!invalid) {
          if (!map_facts.valid || !in.facts.valid) {
            ++st.ohold_skip;
          } else if (SameWrites(map_facts, in.facts)) {
            ++st.ohold_ok;
          } else {
            ++st.ohold_bad;
            RaiseIncident();
            map_facts.valid = false;  // (one per overwrite; the next executed redraw takes a new reference)
          }
        }
      } else if (v == Verdict::kRedraw) {
        if (!window) {
          ++((r.flags & kFlagLate) ? st.late_no_window : st.redraw_no_window);
          if (!(r.flags & kFlagLate)) RaiseIncident();  // a pass the title saw and the recorder did not
        } else {
          st.redraw_win_draws += win_draws;
          map_facts = in.facts;  // (invalid when SH1 has no chain: O-HOLD skips)
        }
        map_drawn = true;  // (a late redraw without a window is base-equivalent: base marks it redrawn too)
        map_serial = r.redraw_serial;
        map_serial_valid = true;
        if (force_pending && r.force_applied >= force_pending_serial) {
          const uint64_t lat = title_frames - force_raise_frame;
          ++st.force_lat_n;
          st.force_lat_sum += lat;
          st.force_lat_max = std::max<uint64_t>(st.force_lat_max, lat);
          force_pending = false;
        }
      } else if (v == Verdict::kNight || v == Verdict::kNoData) {
        if (v == Verdict::kNight) {
          map_drawn = false;  // night clears the map (dawn redraws)
          map_facts.valid = false;
        }
        if (force_pending && r.force_applied >= force_pending_serial) force_pending = false;
      } else {
        // not owned: the own rule draws (its first frame redraws); the owner restarts with a redraw anyway
        map_drawn = false;
        map_serial_valid = false;
        map_facts.valid = false;
        force_pending = false;
      }
      // agree_env / lag (information): today's rule on this frame's own env against the record
      if (in.env_valid && (v == Verdict::kHold || v == Verdict::kRedraw)) {
        const quest_m28c::M12 own = quest_m28c::M12Decide(
            env_m12, quest_m28c::M12InputsFrom(true, in.env_vi, in.env_sun), ParamsOf(r), in.env_now_ns);
        ++st.env_eval;
        if ((own == quest_m28c::M12::kHold) == (v == Verdict::kHold)) ++st.agree_env;
        if (r.valid_in) {
          const float dx = in.env_vi[12] - r.vi[12], dy = in.env_vi[13] - r.vi[13], dz = in.env_vi[14] - r.vi[14];
          const double d = std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz);
          ++st.lag_n;
          st.lag_sum_m += d;
          if (d > 1e-3) ++st.lag_moved;
        }
      }
      had_records = v != Verdict::kNotOwned;
    } else {
      // No record (switched off, N1, a lost title-part record): the own rule runs and its first frame redraws
      // (reset_own_map), so the map stays drawn (clearing map_drawn here made the next holds invalid and tripped
      // the fuse on one lost record); the serial is not known any more.
      had_records = false;
      map_serial_valid = false;
      mirror.synced = false;
    }
    if (pre_record_parts) st.pre_parts += pre_record_parts;
    if ((in.neg == kNegForce || in.neg == kNegIgnoreForce) && ++neg_tick % kNegForceFrames == 0) Raise();
    // the next title frame
    live = false;
    part_has_rec = false;
    parts_before = pre_record_parts = 0;
    window = false;
    leak = leak_replay = leak_late = leak_pre = win_draws = 0;
    leak_amb = {};
    return st.force != raised_before;
  }
  // A record that was never executed (its part was not recorded). title: the part ended at a title Present (its
  // End never ran). A flush part's record still governs the rest of its title frame (it becomes live: the title
  // dropped that frame's window by it). A redraw that did not happen: the map is older than the title thinks
  // (force).
  void Lost(const Record& r, bool recorded_false, bool title) {
    ++(recorded_false ? st.rec_unrecorded : st.rec_lost);
    if (!recorded_false && !title && !live) {
      live = true;
      live_rec = r;
    }
    if (r.verdict == uint8_t(Verdict::kRedraw)) {
      map_serial_valid = false;
      RaiseIncident();
    }
  }
  // Records the worker overwrote in one part before any was executed (redraw: one of them was a redraw).
  void Overwritten(uint32_t n, bool redraw) {
    st.rec_overwritten += n;
    if (redraw) {
      map_serial_valid = false;
      RaiseIncident();
    }
  }
  // S1's serial check on a hold part (TholdShHeld; quest_shh::TholdS1Begin): its own counters; force (once per
  // incident) only when S1 substitutes (gta4_quest_shadow_held 2: a census / count-only S1 never changes the title).
  void NoteS1(bool bad, bool skip, bool substitutes = true) {
    if (bad) {
      ++st.s1_serial_bad;
      if (substitutes) RaiseIncident();
    } else if (skip) {
      ++st.s1_serial_skip;
    }
  }
  // A diagnostic frame executing a hold record (the categories came on while it was in flight; design R5): the
  // window was not captured, there is nothing to draw -- counted, force (the title stops owning at its next feedback).
  void NoteDiagHold() {
    ++st.diag_hold;
    RaiseIncident();
  }
  // SH1's tail of a T-hold part (NdShtEndFrame). seed: 1 seeded, 2 armed without SB's signature, 0 not armed.
  void NoteTail(bool hold, bool sb_recorded, bool r1_recorded, bool r1_copy, uint32_t seed) {
    ++st.tail_frames;
    if (seed == 1) ++st.seeded;
    else if (seed == 2) ++st.seed_miss;
    if (r1_copy) ++st.r1_copy;
    if (!hold) return;
    ++st.tail_hold;
    if (sb_recorded) ++st.sb_rec_hold;
    if (r1_recorded) ++st.r1_rec_hold;
  }
};

// ---- the worker's record slots (graphics_system.cpp through m28_thold.inc's TholdMeta) ------------------------------
// The record of the part being assembled follows its part as current_frame_ / assembly_frame_ do: SwapAssemblyFrame
// SWAPS the slots (a recorder_sync command -- kRegisterShader, kRegisterReflectionTarget, kDeviceCreated /
// kDeviceDestroyed, kTextureLock -- swaps, runs and swaps back; a move would lose the assembly's unexecuted record).
// mark: the index of the next assembled command when the record arrived; title: the part ends at a title Present
// (known at the handoff); overwrites: records overwritten in the slot before any was executed (applied on the
// recorder side: pipelined, the worker never touches the RecMachine while the recorder may run).
struct Slot {
  bool has = false, consumed = false, title = false;
  Record rec;
  uint32_t mark = 0;
  uint32_t overwrites = 0;
  bool overwrote_redraw = false;
};
struct Slots {
  Slot assembly, frame;
  static void Apply(Slot& s, RecMachine& m) {
    if (!s.overwrites) return;
    m.Overwritten(s.overwrites, s.overwrote_redraw);
    s.overwrites = 0;
    s.overwrote_redraw = false;
  }
  // The worker's case of kQuestShadowDecision. pipelined: the assembly slot (the recorder may be busy); else the
  // frame's (the worker is the recorder).
  void WorkerRecord(const Record& r, uint32_t mark, bool pipelined, RecMachine& m) {
    Slot& s = pipelined ? assembly : frame;
    if (s.has && !s.consumed) {  // two records in one part: the first was never executed
      ++s.overwrites;
      s.overwrote_redraw = s.overwrote_redraw || s.rec.verdict == uint8_t(Verdict::kRedraw);
      if (!pipelined) Apply(s, m);
    }
    s.rec = r;
    s.has = true;
    s.consumed = false;
    s.mark = mark;
  }
  // The Present's handoff (the recorder idle), before SwapAssemblyFrame: a record still in the recorder's slot was
  // never reached (its part was not recorded); the handed-off part learns whether it ends at a title Present.
  void BeforeHandoff(bool title, RecMachine& m) {
    Apply(frame, m);
    if (frame.has && !frame.consumed) m.Lost(frame.rec, false, frame.title);
    frame = Slot{};
    assembly.title = title;
  }
  // SwapAssemblyFrame (the recorder idle).
  void Swap(RecMachine& m) {
    std::swap(frame, assembly);
    Apply(frame, m);
  }
  // After RecordNativeFrame (the recorder): not consumed = the part returned before the block; consumed but not
  // recorded = executed in vain.
  void AfterRecord(bool recorded, bool part_has_rec, bool title, RecMachine& m) {
    Apply(frame, m);
    if (frame.has && !frame.consumed) m.Lost(frame.rec, false, title);
    else if (!recorded && part_has_rec) m.Lost(frame.rec, true, title);
    frame = Slot{};
  }
  // A device reset cleared the assembled frame: the records keep their verdicts, their positions are the start.
  void DeviceReset() { frame.mark = assembly.mark = 0; }
};

inline std::string RecLine(uint64_t window, uint32_t cvar, const RecMachine& m) {
  const RecStats& s = m.st;
  const double hr = double(s.hold + s.redraw);
  const double fl = s.force_lat_n ? double(s.force_lat_sum) / double(s.force_lat_n) : 0.0;
  const double lag = s.lag_n ? s.lag_sum_m / double(s.lag_n) : 0.0;
  const double th = s.tail_hold ? double(s.tail_hold) : 1.0, tf = s.tail_frames ? double(s.tail_frames) : 1.0;
  using ull = unsigned long long;
  char line[2048];
  std::snprintf(
      line, sizeof(line),
      "m28-thold w=%llu cvar=%u frames=%llu rec=%llu hold=%llu redraw=%llu night=%llu nodata=%llu notowned=%llu "
      "shadow_r=%.3f no_record=%llu tag_mismatch=%llu verify_ok=%llu verify_bad=%llu verify_skip=%llu hold_leak=%llu "
      "hold_leak_frames=%llu hold_replay=%llu hold_late=%llu hold_pre_mark=%llu hold_cross=%llu "
      "hold_amb=%llu/%llu/%llu hold_amb_frames=%llu hold_invalid=%llu hold_recreated=%llu redraw_no_window=%llu "
      "late_no_window=%llu serial_bad=%llu s1_serial_bad=%llu s1_serial_skip=%llu hold_after_force=%llu "
      "force_flag_ignored=%llu force=%llu force_lat_n=%llu force_lat=%.1f force_lat_max=%llu late=%llu "
      "late_parts=%llu pre_parts=%llu agree_env=%.3f lag_m=%.3f lag_moved=%llu src_postfx=%llu rec_lost=%llu "
      "rec_unrecorded=%llu rec_overwritten=%llu ohold_ok=%llu ohold_bad=%llu ohold_skip=%llu win_draws/redraw_f=%.1f "
      "sbr_frames=%llu tail_frames=%llu seeded=%llu seed_miss=%llu sb_rec/hold_f=%.2f r1_rec/hold_f=%.2f "
      "r1_copy/f=%.2f device_resets=%llu diag_hold=%llu faults=%llu kill_suppressed=%llu killed=%u",
      ull(window), cvar, ull(s.frames), ull(s.rec), ull(s.hold), ull(s.redraw), ull(s.night), ull(s.nodata),
      ull(s.notowned), hr > 0 ? double(s.redraw) / hr : 0.0, ull(s.no_record), ull(s.tag_mismatch), ull(s.verify_ok),
      ull(s.verify_bad), ull(s.verify_skip), ull(s.hold_leak), ull(s.hold_leak_frames), ull(s.hold_replay),
      ull(s.hold_late), ull(s.hold_pre_mark), ull(s.hold_cross), ull(s.hold_leak_amb[quest_m28c::kDraw]),
      ull(s.hold_leak_amb[quest_m28c::kClear]), ull(s.hold_leak_amb[quest_m28c::kResolve]), ull(s.hold_amb_frames),
      ull(s.hold_invalid), ull(s.hold_recreated), ull(s.redraw_no_window), ull(s.late_no_window), ull(s.serial_bad),
      ull(s.s1_serial_bad), ull(s.s1_serial_skip), ull(s.hold_after_force), ull(s.force_flag_ignored), ull(s.force),
      ull(s.force_lat_n), fl, ull(s.force_lat_max), ull(s.late), ull(s.late_parts), ull(s.pre_parts),
      s.env_eval ? double(s.agree_env) / double(s.env_eval) : 0.0, lag, ull(s.lag_moved), ull(s.src_postfx),
      ull(s.rec_lost), ull(s.rec_unrecorded), ull(s.rec_overwritten), ull(s.ohold_ok), ull(s.ohold_bad),
      ull(s.ohold_skip), s.redraw ? double(s.redraw_win_draws) / double(s.redraw) : 0.0, ull(s.sbr_frames),
      ull(s.tail_frames), ull(s.seeded), ull(s.seed_miss), double(s.sb_rec_hold) / th, double(s.r1_rec_hold) / th,
      double(s.r1_copy) / tf, ull(s.device_resets), ull(s.diag_hold), ull(s.faults), ull(s.kill_suppressed),
      m.killed ? 1u : 0u);
  return line;
}

// ---- the title's statistics (one window, kLineFrames presents) ------------------------------------------------
struct TitleStats {
  uint64_t frames = 0, owned = 0, hold = 0, redraw = 0, night = 0, nodata = 0, notowned = 0;
  uint64_t at_cmd = 0, at_present = 0, pre_shadow_cmds = 0, capture_skips = 0, cross_thread = 0;
  std::array<uint64_t, quest_m28c::kKinds> dropped_hold{}, dropped{};
  uint64_t fb_fail = 0, force_seen = 0, force_applied = 0, inverted = 0, no_drop = 0, ignored = 0, unsent = 0;
  // a cached-list replay starting while the title's hold window is open (the window closes; a replayed clear /
  // resolve inside it reaches the recorder, which no longer sees the window base would drop it in)
  uint64_t replay_in_window = 0;
  std::array<uint64_t, kReasons> not_owned_why{};
  // printed only while gta4_quest_shadow_drive_interval != 0: the latest interval, owned decisions in drive mode
  // (kFlagDrive) and the holds of those where today's rule redraws (kFlagDriveCap)
  uint32_t drive_interval = 0;
  uint64_t drive = 0, drive_capped = 0;
  // the latest S1 bit (drive_s1=0: the cap is off), decisions on a repeated env (kDriveBitDup)
  uint32_t drive_held = 0;
  uint64_t drive_dup = 0;
};
inline std::string TitleLine(uint64_t window, uint32_t mode, uint32_t neg, const TitleStats& t) {
  const double f = t.frames ? double(t.frames) : 1.0, h = t.hold ? double(t.hold) : 1.0;
  char line[960];
  std::snprintf(
      line, sizeof(line),
      "m28-thold-title w=%llu mode=%u neg=%u frames=%llu owned=%llu hold=%llu redraw=%llu night=%llu nodata=%llu "
      "notowned=%llu at_cmd=%llu at_present=%llu pre_shadow_cmds/f=%.1f draws/hold_f=%.1f clears/hold_f=%.2f "
      "resolves/hold_f=%.2f night_draws=%llu capture_skips=%llu cross_thread=%llu fb_fail=%llu force_seen=%llu "
      "force_applied=%llu inverted=%llu no_drop=%llu ignored=%llu unsent=%llu replay_in_window=%llu "
      "why_m12off=%llu why_diag=%llu why_killed=%llu why_fb=%llu",
      (unsigned long long)window, mode, neg, (unsigned long long)t.frames, (unsigned long long)t.owned,
      (unsigned long long)t.hold, (unsigned long long)t.redraw, (unsigned long long)t.night,
      (unsigned long long)t.nodata, (unsigned long long)t.notowned, (unsigned long long)t.at_cmd,
      (unsigned long long)t.at_present, double(t.pre_shadow_cmds) / f,
      double(t.dropped_hold[quest_m28c::kDraw]) / h, double(t.dropped_hold[quest_m28c::kClear]) / h,
      double(t.dropped_hold[quest_m28c::kResolve]) / h,
      (unsigned long long)(t.dropped[quest_m28c::kDraw] - t.dropped_hold[quest_m28c::kDraw]),
      (unsigned long long)t.capture_skips, (unsigned long long)t.cross_thread, (unsigned long long)t.fb_fail,
      (unsigned long long)t.force_seen, (unsigned long long)t.force_applied, (unsigned long long)t.inverted,
      (unsigned long long)t.no_drop, (unsigned long long)t.ignored, (unsigned long long)t.unsent,
      (unsigned long long)t.replay_in_window, (unsigned long long)t.not_owned_why[kReasonM12Off], (unsigned long long)t.not_owned_why[kReasonDiag],
      (unsigned long long)t.not_owned_why[kReasonKilled], (unsigned long long)t.not_owned_why[kReasonFeedback]);
  std::string out = line;
  if (t.drive_interval) {
    char drive[160];
    std::snprintf(drive, sizeof(drive), " drive_n=%u drive=%llu drive_capped=%llu drive_s1=%u drive_dup=%llu",
                  t.drive_interval, (unsigned long long)t.drive, (unsigned long long)t.drive_capped, t.drive_held,
                  (unsigned long long)t.drive_dup);
    out += drive;
  }
  return out;
}

// ---- P-T0 (gta4_quest_thold_probe) ------------------------------------------------------------------------------
// Title side. Bit 1: every env submission by source (0 sky sub_82670840, 1 postfx sub_822D1710), incomplete ones by
// the missing field (0x200 sun direction, 0x1000 view inverse), the caller LRs. Bit 2: at the first shadow command
// of a frame, how many env submissions this frame already made and which source was the latest; at the Present, the
// frame's submissions. Bit 4: at the first shadow command, the view inverse of kCurrentViewportGlobal against the
// SceneToGBuffer camera of the same frame (when it ran before) and the last postfx env; the order of the two.
inline constexpr uint32_t kPt0Lrs = 6;
struct Pt0Title {
  uint64_t frames = 0;
  std::array<uint64_t, 2> env{}, miss_sun{}, miss_vi{};
  std::array<std::array<std::pair<uint32_t, uint64_t>, kPt0Lrs>, 2> lrs{};
  std::array<uint64_t, 2> lr_over{};
  // bit 2
  uint64_t first_shadow = 0, no_shadow = 0;
  std::array<uint64_t, 4> env_before{};  // 0, 1, 2, 3+ submissions before the first shadow command
  std::array<uint64_t, 3> latest_src{};  // none, sky, postfx (the latest submission at the first shadow command)
  std::array<uint64_t, 4> env_frame{};   // 0..3+ submissions per frame
  uint64_t seq_lag_sum = 0, seq_lag_n = 0;  // latest any seq - last postfx seq, at the first shadow command
  // bit 4
  uint64_t gbuf_first = 0, shadow_first = 0, vp_none = 0, vp_eq_gbuf = 0, vp_eq_env = 0, vp_other = 0;
  double d_gbuf_sum = 0, d_env_sum = 0;
  uint64_t d_gbuf_n = 0, d_env_n = 0;
};
inline void Pt0NoteLr(Pt0Title& p, uint32_t src, uint32_t lr) {
  for (auto& [l, n] : p.lrs[src]) {
    if (n && l == lr) {
      ++n;
      return;
    }
    if (!n) {
      l = lr;
      n = 1;
      return;
    }
  }
  ++p.lr_over[src];
}
inline bool Pt0Same(const float* a, const float* b, double& d) {
  const double dx = double(a[12]) - b[12], dy = double(a[13]) - b[13], dz = double(a[14]) - b[14];
  d = std::sqrt(dx * dx + dy * dy + dz * dz);
  double dot = 0, la = 0, lb = 0;
  for (int i = 8; i < 11; ++i) {
    dot += double(a[i]) * b[i];
    la += double(a[i]) * a[i];
    lb += double(b[i]) * b[i];
  }
  const double c = (la > 0 && lb > 0) ? dot / std::sqrt(la * lb) : -1.0;
  return d < 0.01 && c > 0.99999;
}
inline std::string Pt0TitleLine(uint64_t window, uint32_t bits, const Pt0Title& p) {
  const double f = p.frames ? double(p.frames) : 1.0;
  std::string lr;
  for (uint32_t s = 0; s < 2; ++s) {
    char b[48];
    std::snprintf(b, sizeof(b), " lr_%s=", s ? "postfx" : "sky");
    lr += b;
    bool first = true;
    for (const auto& [l, n] : p.lrs[s]) {
      if (!n) break;
      std::snprintf(b, sizeof(b), "%s%08X:%.2f", first ? "" : ",", l, double(n) / f);
      lr += b;
      first = false;
    }
    if (first) lr += "-";
  }
  char line[900];
  std::snprintf(
      line, sizeof(line),
      "m28-thold-pt0 w=%llu bits=%u frames=%llu sky/f=%.2f postfx/f=%.2f miss_sun=%llu/%llu miss_vi=%llu/%llu "
      "first_shadow=%llu no_shadow=%llu env_before=%llu/%llu/%llu/%llu latest=none:%llu,sky:%llu,postfx:%llu "
      "env_frame=%llu/%llu/%llu/%llu seq_lag=%.2f gbuf_first=%llu shadow_first=%llu vp_none=%llu vp_eq_gbuf=%llu "
      "vp_eq_env=%llu vp_other=%llu d_gbuf=%.3f d_env=%.3f lr_over=%llu/%llu%s",
      (unsigned long long)window, bits, (unsigned long long)p.frames, double(p.env[0]) / f, double(p.env[1]) / f,
      (unsigned long long)p.miss_sun[0], (unsigned long long)p.miss_sun[1], (unsigned long long)p.miss_vi[0],
      (unsigned long long)p.miss_vi[1], (unsigned long long)p.first_shadow, (unsigned long long)p.no_shadow,
      (unsigned long long)p.env_before[0], (unsigned long long)p.env_before[1], (unsigned long long)p.env_before[2],
      (unsigned long long)p.env_before[3], (unsigned long long)p.latest_src[0], (unsigned long long)p.latest_src[1],
      (unsigned long long)p.latest_src[2], (unsigned long long)p.env_frame[0], (unsigned long long)p.env_frame[1],
      (unsigned long long)p.env_frame[2], (unsigned long long)p.env_frame[3],
      p.seq_lag_n ? double(p.seq_lag_sum) / double(p.seq_lag_n) : 0.0, (unsigned long long)p.gbuf_first,
      (unsigned long long)p.shadow_first, (unsigned long long)p.vp_none, (unsigned long long)p.vp_eq_gbuf,
      (unsigned long long)p.vp_eq_env, (unsigned long long)p.vp_other, p.d_gbuf_n ? p.d_gbuf_sum / p.d_gbuf_n : 0.0,
      p.d_env_n ? p.d_env_sum / p.d_env_n : 0.0, (unsigned long long)p.lr_over[0], (unsigned long long)p.lr_over[1],
      lr.c_str());
  return line;
}
// Recorder side, bit 1: why today's block had no data (the frame's env, the fallback latest env).
struct Pt0Rec {
  uint64_t frames = 0, frame_env = 0, frame_complete = 0, used_latest = 0, nodata = 0;
  uint64_t nd_frame_null = 0, nd_frame_miss_sun = 0, nd_frame_miss_vi = 0, nd_latest_null = 0;
  uint64_t nd_latest_miss_sun = 0, nd_latest_miss_vi = 0, latest_ahead_sum = 0, latest_ahead_n = 0;
};
inline constexpr uint64_t kFieldSun = 0x200, kFieldVi = 0x1000;
// frame_fields / latest_fields: valid_fields (has_* false = no env); seqs for the lead of the latest over the frame's.
inline void Pt0RecNote(Pt0Rec& p, bool has_frame, uint64_t frame_fields, uint64_t frame_seq, bool has_latest,
                       uint64_t latest_fields, uint64_t latest_seq) {
  ++p.frames;
  const uint64_t need = kFieldSun | kFieldVi;
  if (has_frame) ++p.frame_env;
  const bool frame_ok = has_frame && (frame_fields & need) == need;
  if (frame_ok) {
    ++p.frame_complete;
    return;
  }
  ++p.used_latest;
  if (has_frame && has_latest && latest_seq >= frame_seq) {
    p.latest_ahead_sum += latest_seq - frame_seq;
    ++p.latest_ahead_n;
  }
  if (has_latest && (latest_fields & need) == need) return;
  ++p.nodata;
  if (!has_frame) ++p.nd_frame_null;
  else {
    if (!(frame_fields & kFieldSun)) ++p.nd_frame_miss_sun;
    if (!(frame_fields & kFieldVi)) ++p.nd_frame_miss_vi;
  }
  if (!has_latest) ++p.nd_latest_null;
  else {
    if (!(latest_fields & kFieldSun)) ++p.nd_latest_miss_sun;
    if (!(latest_fields & kFieldVi)) ++p.nd_latest_miss_vi;
  }
}
inline std::string Pt0RecLine(uint64_t window, const Pt0Rec& p) {
  char line[600];
  std::snprintf(line, sizeof(line),
                "m28-thold-pt0-rec w=%llu frames=%llu frame_env=%llu frame_complete=%llu used_latest=%llu "
                "nodata=%llu nd_frame_null=%llu nd_frame_miss_sun=%llu nd_frame_miss_vi=%llu nd_latest_null=%llu "
                "nd_latest_miss_sun=%llu nd_latest_miss_vi=%llu latest_ahead=%.2f",
                (unsigned long long)window, (unsigned long long)p.frames, (unsigned long long)p.frame_env,
                (unsigned long long)p.frame_complete, (unsigned long long)p.used_latest, (unsigned long long)p.nodata,
                (unsigned long long)p.nd_frame_null, (unsigned long long)p.nd_frame_miss_sun,
                (unsigned long long)p.nd_frame_miss_vi, (unsigned long long)p.nd_latest_null,
                (unsigned long long)p.nd_latest_miss_sun, (unsigned long long)p.nd_latest_miss_vi,
                p.latest_ahead_n ? double(p.latest_ahead_sum) / double(p.latest_ahead_n) : 0.0);
  return line;
}

// ---- C0a / C0c census of the T3 candidate (gta4_quest_thold_phase 1; count only) -------------------------------
// C0a: sub_82524320 (the BuildDrawList candidate of the shadow phase class, vtable 0x82023814) per instance: vtable,
// slots +28 / +32 / +36, the retail id, +60 (ortho), +2352 (context), calls; per frame the calls and the main-thread
// microseconds of the build; the sun instance's camera (phase + 176) against kCurrentViewportGlobal and the env.
// C0c: the render thread from the first cascade begin (sub_82272428) to the last cascade end (sub_822728D8) per
// frame, split by the frame's T-hold verdict (hold / redraw / other), plus the ortho visibility tests (sub_821D6DD0) /
// frame and the calls of the finale candidate sub_82272240 by (LR, r6, r7): it is a shared helper (three direct
// callers besides the pointer the pass hands to sub_825244F0), so it only tells which call is the pass's.
inline constexpr uint32_t kSunVtable = 0x82023814u, kPhaseRows = 8, kFinaleRows = 6;
struct PhaseRow {
  uint32_t phase = 0, vtable = 0, s28 = 0, s32 = 0, s36 = 0, id = 0xFFFFFFFFu, v60 = 0, ctx = 0;
  uint64_t calls = 0, ns = 0;
  uint32_t thread_present = 0, thread_other = 0;
};
struct FinaleRow {
  uint32_t lr = 0, r6 = 0, r7 = 0;
  uint64_t n = 0;
};
struct PhaseCensus {
  uint64_t frames = 0, calls = 0, build_ns = 0, rows_over = 0;
  std::array<PhaseRow, kPhaseRows> rows{};
  uint64_t cam_n = 0, cam_eq_global = 0, cam_eq_env = 0, cam_none = 0;
  // C0c: [0] hold, [1] redraw, [2] other / not owned
  std::array<uint64_t, 3> pass_frames{}, pass_ns{}, cascades{};
  uint64_t ortho_tests = 0, cascade_ends = 0, unmatched_end = 0;
  std::array<FinaleRow, kFinaleRows> finale{};
  uint64_t finale_over = 0;
};
inline void PhaseNoteFinale(PhaseCensus& c, uint32_t lr, uint32_t r6, uint32_t r7) {
  for (FinaleRow& f : c.finale) {
    if (f.n && f.lr == lr && f.r6 == r6 && f.r7 == r7) {
      ++f.n;
      return;
    }
    if (!f.n) {
      f = {lr, r6, r7, 1};
      return;
    }
  }
  ++c.finale_over;
}
inline PhaseRow& PhaseRowFor(PhaseCensus& c, uint32_t phase, bool& fresh) {
  fresh = false;
  for (PhaseRow& r : c.rows) {
    if (r.calls && r.phase == phase) return r;
    if (!r.calls) {
      r = PhaseRow{};
      r.phase = phase;
      fresh = true;
      return r;
    }
  }
  ++c.rows_over;
  return c.rows[kPhaseRows - 1];
}
inline std::string PhaseLine(uint64_t window, const PhaseCensus& c) {
  const double f = c.frames ? double(c.frames) : 1.0;
  std::string rows;
  for (const PhaseRow& r : c.rows) {
    if (!r.calls) break;
    char b[200];
    std::snprintf(b, sizeof(b), " [%08X vt=%08X%s s28=%08X s32=%08X s36=%08X id=%d o60=%u ctx=%d calls/f=%.2f us=%.1f "
                  "thr=%u/%u]",
                  r.phase, r.vtable, r.vtable == kSunVtable ? "*" : "", r.s28, r.s32, r.s36, int(r.id), r.v60,
                  int(r.ctx), double(r.calls) / f, r.calls ? double(r.ns) * 1e-3 / double(r.calls) : 0.0,
                  r.thread_present, r.thread_other);
    rows += b;
  }
  const auto ms = [&](int i) { return c.pass_frames[i] ? double(c.pass_ns[i]) * 1e-6 / double(c.pass_frames[i]) : 0.0; };
  std::string fin;
  for (const FinaleRow& r : c.finale) {
    if (!r.n) break;
    char b[64];
    std::snprintf(b, sizeof(b), "%s%08X:%u:%u:%.2f", fin.empty() ? "" : ",", r.lr, r.r6, r.r7, double(r.n) / f);
    fin += b;
  }
  if (fin.empty()) fin = "-";
  char line[1800];
  std::snprintf(line, sizeof(line),
                "m28-thold-phase w=%llu frames=%llu build_calls/f=%.2f build_us/f=%.1f cam=%llu eq_global=%llu "
                "eq_env=%llu cam_none=%llu pass_ms hold=%.3f(%llu) redraw=%.3f(%llu) other=%.3f(%llu) "
                "cascades/f=%.2f ortho_tests/f=%.1f cascade_ends=%llu unmatched_end=%llu rows_over=%llu fin=%s "
                "fin_over=%llu",
                (unsigned long long)window, (unsigned long long)c.frames, double(c.calls) / f,
                double(c.build_ns) * 1e-3 / f, (unsigned long long)c.cam_n, (unsigned long long)c.cam_eq_global,
                (unsigned long long)c.cam_eq_env, (unsigned long long)c.cam_none, ms(0),
                (unsigned long long)c.pass_frames[0], ms(1), (unsigned long long)c.pass_frames[1], ms(2),
                (unsigned long long)c.pass_frames[2],
                double(c.cascades[0] + c.cascades[1] + c.cascades[2]) / f, double(c.ortho_tests) / f,
                (unsigned long long)c.cascade_ends, (unsigned long long)c.unmatched_end,
                (unsigned long long)c.rows_over, fin.c_str(), (unsigned long long)c.finale_over);
  return std::string(line) + rows;
}

}  // namespace quest_thold
