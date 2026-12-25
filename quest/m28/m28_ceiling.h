// CPU ceiling arms. MEASUREMENT ONLY: nothing here is a feature; every arm is off by default.
//   (1) title shadow skip (gta4_quest_m28_title_shskip): on frames the adaptive shadow policy keeps the map, the
//       title does not capture the shadow-map draws (nor the clears / resolves of the shadow window), so title,
//       worker, retirer (and the recorder's skip loop) never see them. The title predicts the hold from the previous
//       frame's environment (inexact by design); the recorder counts how often the prediction disagrees with its own
//       rule (quest/m28/m28_ceiling.inc, the title side in gta4-recomp/src/gta4_native_hooks.cpp).
//   (2) nodrain (gta4_quest_m28_nodrain): the closest SAFE ceiling of "the recorder does not wait for Drain": the
//       title's present slot is released when the recorder enters the GtaVkPlay drain instead of after the submit;
//       plus the per-frame distribution of the drain wait (see the doc for why the drain itself cannot be removed).
//   (3) backpressure (gta4_quest_m28_bp, default 0; free unless the producer actually blocks): the wall time the
//       producer spends in render_condition_ waits (lean flush carrier, SubmitTitleCommand, texture lock), per site
//       and reason, plus the title's wait for a synchronous texture lock to execute on the worker.
// Pure header: standard library only (host test quest/m28/tests/m28_ceiling_tests.cpp). Included at global scope (the
// test, gta4_native_hooks.cpp) and inside namespace rex::graphics::gta4_native (graphics_system.cpp through
// quest/m28/m28_ceiling.inc); every function is inline.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_m28c {

// ---- (1) the rule, mirrored ------------------------------------------------------------------------------------
// The recorder's rule (graphics_system.cpp, RecordNativeFrame, gta4_quest_shadow_update == 1 and
// gta4_native_shadow_interval == 1, not a diagnostic frame): night when the sun's unit height is below
// gta4_quest_shadow_night_sun_z (the map is cleared, have_map = false); otherwise redraw when not adaptive, without a
// map, after a move > move_m, a view turn > turn_deg, a sun turn > sun_deg (gta4_quest_shadow_sun_deg, 0.25 by
// default; T-hold: the title used a 0.25f literal while the recorder read the cvar) or an age >= max_ms; else hold.
// The same float / double mix as the recorder (the comparisons give the same answer for the same inputs).
struct M12Params {
  bool adaptive = true;
  double move_m = 0.25, turn_deg = 1.0, sun_deg = 0.25;
  uint32_t max_ms = 100;
  double night_sun_z = -0.05;
  // Issue 5 drive cap (gta4_quest_shadow_drive_interval / _mps; M12Drive below). 0 = off = today.
  uint32_t drive_interval = 0;
  double drive_mps = 6.0;
  // S1 substitutes (gta4_quest_shadow_held == 2): a held map is sampled with the matrices it was rendered with.
  // Drive mode requires it (without it the cap makes static shadows slide); false = the cap is off.
  bool drive_held = false;
};
struct M12Inputs {
  bool valid = false;  // sun direction and view inverse both present
  std::array<float, 3> position{}, forward{}, sun{};
  // the env's source_sequence (EnvironmentalDataV2, monotonic, non-zero); 0 = unknown (every decision samples
  // the speed, as before the fix). Only the drive cap's speed sample reads it.
  uint64_t seq = 0;
};
// Row-major view inverse (EnvironmentalDataV2::view_inverse_matrix): row 3 is the position, row 2 the view axis.
inline M12Inputs M12InputsFrom(bool valid, const float* view_inverse16, const float* sun_direction4,
                               uint64_t seq = 0) {
  M12Inputs in;
  in.valid = valid;
  if (!valid) return in;
  in.seq = seq;
  in.position = {view_inverse16[12], view_inverse16[13], view_inverse16[14]};
  in.forward = {view_inverse16[8], view_inverse16[9], view_inverse16[10]};
  in.sun = {sun_direction4[0], sun_direction4[1], sun_direction4[2]};
  return in;
}
// While the camera moves faster than drive_mps the sun-shadow map is redrawn at most once per drive_interval decisions.
// Precisely, in drive mode (drive_interval > 0, adaptive, a map kept, a speed sample with drive_mps < speed <=
// kDriveMaxMps) a redraw that today's rule asks for is executed only when ANY of:
//   - decisions since the last redraw >= drive_interval (the redraw's own = 0);
//   - the sun turned more than sun_deg (today's sun term, unchanged);
//   - the view turned more than kDriveCutDeg since the last redraw (a camera cut / look-back; replaces turn_deg);
//   - the map is older than drive_interval * max_ms (a stall guard; replaces the max_ms age term, which alone would
//     redraw every ~3 frames at 28 fps and defeat the cap).
// move_m is not used in drive mode (at 15 m/s every frame moves > 0.25 m). The cap only removes redraws: a drive
// decision redraws only where today's rule redraws too. Not drive mode (interval 0, slower, no speed sample, a jump
// faster than kDriveMaxMps = a cut / teleport, no map, not adaptive): today's rule exactly. Night and no data reset the
// drive state (the night rule is unchanged); night -> day redraws at once (no map). The speed sample: the camera
// distance between two consecutive day decisions over their clock difference, only when that difference is in
// (0, kDriveSpeedMaxDtNs]. Without S1 (gta4_quest_shadow_held 2) a held map is sampled with this frame's matrices: static
// shadows then slide by up to the camera's travel between redraws (speed * N / fps; 15 m/s, N 3, 28 fps: 1.6 m).
//   1. drive mode requires S1 (M12Params::drive_held); interval > 0 without it is today's rule (M12Drive::blocked,
//      a one-time warning line: M12DriveWarn).
//   2. the speed sample is taken only from a NEWER env (M12Inputs::seq > the previous sample's): a repeated or older
//      env (the title's at_cmd / late decisions on the same postfx env, the recorder's fallback to its latest env)
//      keeps the previous speed and drive mode and does not move the previous sample (M12Drive::dup); drive mode then
//      lasts only while the previous sample is at most kDriveSpeedMaxDtNs old. seq 0 = unknown: every decision
//      samples. Hysteresis: drive mode starts above drive_mps and ends at or below kDriveExitFrac * drive_mps.
inline constexpr int64_t kDriveSpeedMaxDtNs = 250000000;
inline constexpr double kDriveMaxMps = 80.0;
inline constexpr float kDriveCutDeg = 30.0f;
inline constexpr double kDriveExitFrac = 0.8;
struct M12Drive {
  std::array<float, 3> prev_position{};
  int64_t prev_ns = 0;
  uint64_t prev_seq = 0;  // the env sequence of the previous sample (0 = unknown)
  bool have_prev = false;
  uint32_t frames = 0;  // day decisions since the last redraw
  bool active = false;  // drive mode (the hysteresis reads the previous decision's)
  // the last decision (outputs only, never read back by the rule)
  float speed_mps = 0.0f;  // the last speed sample (kept over a repeated env)
  bool capped = false;     // a hold where today's rule redraws
  bool dup = false;        // the env was not newer than the previous sample's: no new sample
  bool blocked = false;    // drive_interval > 0 without S1 (drive_held): the cap is off
};
struct M12State {
  std::array<float, 3> last_position{}, last_forward{}, last_sun{};
  int64_t last_render_ns = 0;
  bool have_map = false;
  M12Drive drive;
};
enum class M12 : uint8_t { kRedraw, kHold, kNight, kNoData };
inline float M12AngleDeg(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  const float la = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
  const float lb = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
  if (la < 1e-6f || lb < 1e-6f) return 180.0f;
  const float c = std::clamp((a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb), -1.0f, 1.0f);
  return std::acos(c) * 57.29578f;
}
// One day decision's drive step (shared by M12Decide and the recorder's own rule in graphics_system.cpp
// RecordNativeFrame). base = today's verdict; turn_deg = the view turn since the last redraw; sun_over = today's sun
// term; age_ns = now - the last redraw. Samples the speed, counts the decision and returns the verdict (base when not
// in drive mode). seq = the env's source_sequence (0 = unknown). The caller sets d.frames = 0 on a redraw; night / no
// data reset d.
inline bool M12DriveApply(M12Drive& d, const M12Params& p, const std::array<float, 3>& position, uint64_t seq,
                          int64_t now_ns, bool base, bool have_map, float turn_deg, bool sun_over, int64_t age_ns) {
  // (fix 1) without S1 the cap never applies (the speed is still tracked, as with interval 0)
  const bool eligible = p.drive_interval > 0 && p.drive_held && p.adaptive && have_map;
  d.blocked = p.drive_interval > 0 && !p.drive_held;
  if (d.frames < 0xFFFFFFFFu) ++d.frames;
  // (fix 2) a repeated / older env: no sample; the previous speed and drive mode stay while that sample is fresh
  d.dup = seq != 0 && d.have_prev && d.prev_seq != 0 && seq <= d.prev_seq;
  if (d.dup) {
    d.active = eligible && d.active && now_ns > d.prev_ns && now_ns - d.prev_ns <= kDriveSpeedMaxDtNs;
  } else {
    float speed = 0.0f;
    if (d.have_prev && now_ns > d.prev_ns && now_ns - d.prev_ns <= kDriveSpeedMaxDtNs) {
      const float dx = position[0] - d.prev_position[0], dy = position[1] - d.prev_position[1],
                  dz = position[2] - d.prev_position[2];
      speed = float(double(std::sqrt(dx * dx + dy * dy + dz * dz)) / (double(now_ns - d.prev_ns) * 1e-9));
    }
    d.prev_position = position;
    d.prev_ns = now_ns;
    d.prev_seq = seq;
    d.have_prev = true;
    d.speed_mps = speed;
    // (fix 2) hysteresis: enter above drive_mps, stay above kDriveExitFrac * drive_mps (no sample = speed 0: out)
    const double enter = d.active ? p.drive_mps * kDriveExitFrac : p.drive_mps;
    d.active = eligible && double(speed) > enter && double(speed) <= kDriveMaxMps;
  }
  d.capped = false;
  if (!d.active) return base;
  const bool allow = d.frames >= p.drive_interval || sun_over || turn_deg > kDriveCutDeg ||
                     age_ns >= int64_t(p.max_ms) * int64_t(p.drive_interval) * 1000000;
  d.capped = base && !allow;
  return base && allow;
}
inline M12 M12Decide(M12State& s, const M12Inputs& in, const M12Params& p, int64_t now_ns) {
  if (!in.valid) {
    s.have_map = false;  // render normally and start over
    s.drive = {};
    return M12::kNoData;
  }
  const float sun_length = std::sqrt(in.sun[0] * in.sun[0] + in.sun[1] * in.sun[1] + in.sun[2] * in.sun[2]);
  if (sun_length > 1e-6f && in.sun[2] / sun_length < float(p.night_sun_z)) {
    s.have_map = false;  // the map is cleared: redraw at dawn
    s.drive = {};
    return M12::kNight;
  }
  const float dx = in.position[0] - s.last_position[0], dy = in.position[1] - s.last_position[1],
              dz = in.position[2] - s.last_position[2];
  bool redraw = !p.adaptive || !s.have_map || std::sqrt(dx * dx + dy * dy + dz * dz) > p.move_m ||
                M12AngleDeg(in.forward, s.last_forward) > p.turn_deg ||
                M12AngleDeg(in.sun, s.last_sun) > float(p.sun_deg) ||
                now_ns - s.last_render_ns >= int64_t(p.max_ms) * 1000000;
  // The drive cap (interval 0: the state is tracked, the verdict is today's).
  redraw = M12DriveApply(s.drive, p, in.position, in.seq, now_ns, redraw, s.have_map,
                         M12AngleDeg(in.forward, s.last_forward), M12AngleDeg(in.sun, s.last_sun) > float(p.sun_deg),
                         now_ns - s.last_render_ns);
  if (!redraw) return M12::kHold;
  s.last_position = in.position;
  s.last_forward = in.forward;
  s.last_sun = in.sun;
  s.last_render_ns = now_ns;
  s.have_map = true;
  s.drive.frames = 0;
  return M12::kRedraw;
}
// the one-time warning while drive_interval > 0 without S1 (the cap is off then). Note() returns true once per
// such stretch (re-armed when the interval is 0 or S1 is on again). One instance per calling thread.
struct M12DriveWarn {
  bool warned = false;
  bool Note(uint32_t drive_interval, bool drive_held) {
    const bool blocked = drive_interval > 0 && !drive_held;
    const bool fire = blocked && !warned;
    warned = blocked;
    return fire;
  }
};

// The recorder's shadow-map target test (shadow_map_targets in RecordNativeFrame): no colour target 0 and a square
// depth-stencil surface of 512 and up. On the title the same test reads the guest device: RT0 handle (a bound RT0
// always has width >= 1, so "width 0" is "no RT0"), the depth-stencil handle and its packed dimensions (surface + 36,
// decoded as CaptureSurfaceDescriptor does).
inline uint32_t Rotl32(uint32_t v, unsigned s) { return s ? (v << s) | (v >> (32 - s)) : v; }
inline uint32_t SurfaceWidth(uint32_t packed) { return (Rotl32(packed, 14) & 0x3FFFu) + 1; }
inline uint32_t SurfaceHeight(uint32_t packed) { return (Rotl32(packed, 29) & 0x7FFFu) + 1; }
inline bool ShadowTargets(uint32_t rt0_handle, uint32_t ds_handle, uint32_t ds_packed_dimensions) {
  if (rt0_handle || !ds_handle) return false;
  const uint32_t w = SurfaceWidth(ds_packed_dimensions), h = SurfaceHeight(ds_packed_dimensions);
  return w >= 512 && w == h;
}

// The recorder's drops on a frame whose map is kept: a draw into the shadow targets; a clear or resolve into them or
// inside the shadow window (opened by a shadow draw, closed by the next other draw). The title mirrors it on the
// captured command stream of a held frame (the window resets at the Present, as the recorder's at command 0).
enum Kind : uint32_t { kDraw = 0, kClear = 1, kResolve = 2, kKinds = 3 };
struct TitleWindow {
  bool open = false;
};
inline bool TitleDrop(TitleWindow& w, Kind kind, bool shadow_targets) {
  if (kind == kDraw) {
    w.open = shadow_targets;
    return shadow_targets;
  }
  return shadow_targets || w.open;
}

// Title side statistics (one window, ~150 presents while the arm is on).
struct ShskipTitle {
  uint64_t frames = 0, hold = 0, noenv = 0, night = 0, m12off = 0;
  std::array<uint64_t, kKinds> dropped{};       // all frames
  std::array<uint64_t, kKinds> dropped_hold{};  // on frames tagged hold
};
inline std::string ShskipTitleLine(uint64_t window, uint32_t mode, const ShskipTitle& t) {
  const double f = t.frames ? double(t.frames) : 1.0, h = t.hold ? double(t.hold) : 1.0;
  char line[320];
  std::snprintf(line, sizeof(line),
                "m28-shskip-title w=%llu mode=%u frames=%llu hold=%llu hold_share=%.3f draws/hold_f=%.1f "
                "clears/hold_f=%.2f resolves/hold_f=%.2f draws/f=%.1f noenv=%llu night=%llu m12off=%llu",
                (unsigned long long)window, mode, (unsigned long long)t.frames, (unsigned long long)t.hold,
                double(t.hold) / f, double(t.dropped_hold[kDraw]) / h, double(t.dropped_hold[kClear]) / h,
                double(t.dropped_hold[kResolve]) / h, double(t.dropped[kDraw]) / f, (unsigned long long)t.noenv,
                (unsigned long long)t.night, (unsigned long long)t.m12off);
  return line;
}

// Recorder side: the title's decision (PresentCommand::quest_source_skip bit kQuestSourceSkipM28ShadowHold) against
// the recorder's own rule on the same frame. The title is authoritative while the arm is on (its schedule decides
// which frames redraw; the recorder's state follows the frames that actually redraw), so `stale` (the title kept a
// map the recorder would have redrawn) and `extra` (the title redrew a map the recorder would have kept) are the
// prediction errors of a one-frame-old input and another clock, not a drift of two independent schedules.
struct ShskipRec {
  uint64_t frames = 0, title_hold = 0;
  uint64_t evaluated = 0, real_hold = 0, agree = 0, stale = 0, extra = 0;
  uint64_t noeval = 0, noeval_hold = 0, night_hold = 0;  // Not evaluated (night / no data / diagnostic / mode)
  uint64_t leak_draws = 0;                                // shadow-target draws that still reached a held frame
  uint64_t redraw_frames = 0, redraw_draws = 0;           // frames that kept the draws, and their shadow draws
  // SH1 (quest/deferred/nd_sh_tail.inc, gta4_quest_nd_sh) on arm frames: a held frame's window and R0 never reach the
  // recorder, so its SH1 frame arms a seed (NdShtArmHeldSeed): SB's signature finds them seen and dropped right before
  // it (`seeded`), or `seed_miss` (no chain remembered / no SB-like draw). The tail of the arm frames that ran SH1:
  // SB / R1 recorded on held
  // frames (base: T5(b) drops both on most held frames -- GTA4ND sh-tail held_skipped / skip_frames), R1 as a copy on
  // any frame (base with bit 2: a swap once the 120-frame trust holds).
  uint64_t seeded = 0, seed_miss = 0;
  uint64_t tail_frames = 0, tail_hold = 0, sb_rec_hold = 0, r1_rec_hold = 0, r1_copy = 0;
};
// One evaluated frame. Returns the effective redraw (the title's decision).
inline bool ShskipRecEvaluated(ShskipRec& r, bool title_hold, bool real_redraw) {
  ++r.evaluated;
  if (!real_redraw) ++r.real_hold;
  if (title_hold == !real_redraw) ++r.agree;
  else if (title_hold) ++r.stale;
  else ++r.extra;
  return !title_hold;
}
inline std::string ShskipRecLine(uint64_t window, uint32_t cvar, const ShskipRec& r) {
  const double e = r.evaluated ? double(r.evaluated) : 1.0, h = r.title_hold ? double(r.title_hold) : 1.0,
               d = r.redraw_frames ? double(r.redraw_frames) : 1.0;
  const double th = r.tail_hold ? double(r.tail_hold) : 1.0, tf = r.tail_frames ? double(r.tail_frames) : 1.0;
  char line[560];
  std::snprintf(line, sizeof(line),
                "m28-shskip w=%llu cvar=%u frames=%llu title_hold=%llu evaluated=%llu real_hold=%llu agree=%.3f "
                "stale=%llu extra=%llu noeval=%llu noeval_hold=%llu night_hold=%llu leak_draws/hold_f=%.2f "
                "shadow_draws/redraw_f=%.1f seeded=%llu seed_miss=%llu tail_frames=%llu sb_rec/hold_f=%.3f "
                "r1_rec/hold_f=%.3f r1_copy/f=%.3f",
                (unsigned long long)window, cvar, (unsigned long long)r.frames, (unsigned long long)r.title_hold,
                (unsigned long long)r.evaluated, (unsigned long long)r.real_hold, double(r.agree) / e,
                (unsigned long long)r.stale, (unsigned long long)r.extra, (unsigned long long)r.noeval,
                (unsigned long long)r.noeval_hold, (unsigned long long)r.night_hold, double(r.leak_draws) / h,
                double(r.redraw_draws) / d, (unsigned long long)r.seeded, (unsigned long long)r.seed_miss,
                (unsigned long long)r.tail_frames, double(r.sb_rec_hold) / th, double(r.r1_rec_hold) / th,
                double(r.r1_copy) / tf);
  return line;
}

// The Set* stream of the shadow pass is NOT removed by the arm (the skip is 's: draws / clears / resolves only):
// every Set* of a held window still goes through the producer (coalesced into producer_pending_state_) and is applied
// by the worker. Producer side, per frame (the Present's tag): Set* absorbed and pending bytes handed on with
// captured commands, split into held (index 1) and redrawn (index 0) frames; held ~ redrawn = the Set* cost stays.
struct ShskipPend {
  std::array<uint64_t, 2> frames{}, sets{}, bytes{};
};
inline std::string ShskipPendLine(uint64_t window, const ShskipPend& p) {
  const double h = p.frames[1] ? double(p.frames[1]) : 1.0, r = p.frames[0] ? double(p.frames[0]) : 1.0;
  char line[320];
  std::snprintf(line, sizeof(line),
                "m28-shskip-pend w=%llu hold_f=%llu redraw_f=%llu sets/hold_f=%.1f sets/redraw_f=%.1f "
                "pend_kb/hold_f=%.2f pend_kb/redraw_f=%.2f",
                (unsigned long long)window, (unsigned long long)p.frames[1], (unsigned long long)p.frames[0],
                double(p.sets[1]) / h, double(p.sets[0]) / r, double(p.bytes[1]) / 1024.0 / h,
                double(p.bytes[0]) / 1024.0 / r);
  return line;
}

// ---- (2) the drain wait, per frame -----------------------------------------------------------------------------------
// Histogram of the recorder's wall in quest_stereo::EndFrame (the GtaVkPlay Drain): 0.25 ms buckets up to 16 ms, the
// last bucket collects the rest. Percentiles report the bucket's upper edge (an over-estimate of at most 0.25 ms).
inline constexpr uint32_t kDrainBuckets = 65;
inline constexpr uint64_t kDrainBucketNs = 250000;
struct DrainHist {
  std::array<uint32_t, kDrainBuckets> b{};
  uint64_t n = 0, sum_ns = 0, max_ns = 0;
  void Add(uint64_t ns) {
    const uint64_t i = ns / kDrainBucketNs;
    ++b[i < kDrainBuckets - 1 ? i : kDrainBuckets - 1];
    ++n;
    sum_ns += ns;
    max_ns = std::max(max_ns, ns);
  }
  double PercentileMs(double p) const {
    if (!n) return 0;
    const uint64_t want = uint64_t(std::ceil(p * double(n)));
    uint64_t seen = 0;
    for (uint32_t i = 0; i < kDrainBuckets; ++i) {
      seen += b[i];
      if (seen >= std::max<uint64_t>(want, 1)) {
        return i == kDrainBuckets - 1 ? double(max_ns) * 1e-6 : double((i + 1) * kDrainBucketNs) * 1e-6;
      }
    }
    return double(max_ns) * 1e-6;
  }
};
struct Nodrain {
  uint64_t frames = 0, early = 0, unblocked = 0, lead_ns = 0;
  DrainHist drain;
};
inline std::string NodrainLine(uint64_t window, uint32_t bits, const Nodrain& s) {
  const double f = s.frames ? double(s.frames) : 1.0, e = s.early ? double(s.early) : 1.0;
  char line[320];
  std::snprintf(line, sizeof(line),
                "m28-nodrain w=%llu bits=%u frames=%llu early=%llu unblocked=%llu lead_ms/early=%.3f drain_ms/f=%.3f "
                "drain_p50=%.2f drain_p90=%.2f drain_p99=%.2f drain_max=%.2f",
                (unsigned long long)window, bits, (unsigned long long)s.frames, (unsigned long long)s.early,
                (unsigned long long)s.unblocked, double(s.lead_ns) * 1e-6 / e, double(s.drain.sum_ns) * 1e-6 / f,
                s.drain.PercentileMs(0.5), s.drain.PercentileMs(0.9), s.drain.PercentileMs(0.99),
                double(s.drain.max_ns) * 1e-6);
  return line;
}

// ---- (3) backpressure ------------------------------------------------------------------------------------------------
// Sites of the producer's render_condition_ wait (the queue capacity). Reason bits at the wait's entry: 1 the queue
// is full (kMaximumQueuedCommands), 2 the title is gta4_native_max_queued_frames presents ahead. kBpLockSync is not a
// capacity wait: the title waiting for its synchronous texture lock to run on the worker (queue + execution, flush
// and readback included); it is reported apart (lock_sync_*), outside bp_ms / waits / max_ms, inside blocked_ms.
enum BpSite : uint32_t { kBpLean = 0, kBpSubmit = 1, kBpLock = 2, kBpLockSync = 3, kBpSites = 4 };
inline constexpr uint32_t kBpWhyQueue = 1, kBpWhyPresents = 2;
struct Bp {
  std::array<uint64_t, kBpSites> ns{}, waits{};
  uint64_t why_queue = 0, why_presents = 0, max_ns = 0;  // (max_ns: the capacity sites only)
};
inline std::string BpLine(uint64_t window, uint64_t frames, const Bp& b) {
  const double f = frames ? double(frames) : 1.0;
  const uint64_t ns = b.ns[kBpLean] + b.ns[kBpSubmit] + b.ns[kBpLock];
  const uint64_t waits = b.waits[kBpLean] + b.waits[kBpSubmit] + b.waits[kBpLock];
  char line[440];
  std::snprintf(line, sizeof(line),
                "m28-bp w=%llu frames=%llu bp_ms/f=%.3f waits/f=%.2f max_ms=%.2f lean_ms/f=%.3f submit_ms/f=%.3f "
                "lock_ms/f=%.3f why_queue=%llu why_presents=%llu lock_sync_ms/f=%.3f lock_syncs/f=%.2f "
                "blocked_ms/f=%.3f",
                (unsigned long long)window, (unsigned long long)frames, double(ns) * 1e-6 / f, double(waits) / f,
                double(b.max_ns) * 1e-6, double(b.ns[kBpLean]) * 1e-6 / f, double(b.ns[kBpSubmit]) * 1e-6 / f,
                double(b.ns[kBpLock]) * 1e-6 / f, (unsigned long long)b.why_queue,
                (unsigned long long)b.why_presents, double(b.ns[kBpLockSync]) * 1e-6 / f,
                double(b.waits[kBpLockSync]) / f, double(ns + b.ns[kBpLockSync]) * 1e-6 / f);
  return line;
}

// Lines every ~150 frames per knob.
inline constexpr uint64_t kLineFrames = 150;

}  // namespace quest_m28c
