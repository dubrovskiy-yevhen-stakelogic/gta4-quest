#pragma once
// RDR1 VrBody.h's head lock - the whole body shifted horizontally so that the model's head joint sits on the neck-model
// target behind the VR eye (a lean / a step inside the play space moves the body under the HMD). Pure, host-tested
// (quest/vr/tests/vr_arm_ik_tests.cpp TestHeadLock*, TestLockWire*).
// step 7W (wired): debug.gta4.vr_head_lock 1 (0 default, only with vr_arm_rdr 1). The camera hook publishes the eye
// (gta4_vr_head_lock_link.h), the skeleton hook (gta4_vr_arm_rdr.inc ArmRdrHeadLock, between StoreHeadLocal and the
// wheel fit) runs RunLock below = WireStep (refusals, inputs) + LockStep + ShiftGlobals. The camera's main path reads
// g_head_local stored BEFORE the shift (no loop); its two fallback reads (the sub_822FC408 bone, g_head_world) see the
// shifted globals: a sample built from them is never a live target (kLocalOk) and the camera subtracts the applied
// shift from them (gta4_vr_head_lock_link.h UnshiftHead).
//
// RDR1 verbatim (native\src\vr\VrBody.h): neckTarget (913-924), softLimit (927-930), the lock block (1475-1515) and its
// constants (Config :128 lockMaxCm 75, :136 neckBack 0.08 / neckDown 0.075, :144 unfreezeS 0.35, :145 lockBreakCm 15,
// :146 holdS 0.5 / lockKnee 0.8, rampS 0.2; Frame :252 eyeBack 0.10). Deviations (ours, marked):
//  - GTA IV rebuilds every global from the locals in sub_828D5060, so nothing is baked into L0: bakedT is 0 at the start of
//    every update and delta = wantT (the body yaw port does the same with acc, gta4_vr_body_logic.h BodyYawUpdate).
//  - The freeze / breakaway inputs are the body yaw state's (BodyYawStep::frozen_now, BodyYawState::breakaway); the
//    lock keeps its own frozen / unfreezeT copy (RDR1 shares them with the yaw block; the port already runs the yaw's
//    copy of the same bookkeeping) and reports a break-by-lock through *breakaway.
//  - Z up (GTA IV world), upm 1 (metres).
#include <cmath>
#include <cstdint>

#include "gta4_vr_arm_body.h"
#include "gta4_vr_body_eye_logic.h"  // EYE: g_body (CAMERA BODY) = the lock's default (gta4_vr_arm_rdr.inc)
#include "gta4_vr_body_dip_logic.h"  // DIP: BODY UNDER EYE, the vertical shift added to the lock's (WireStep)
#include "gta4_vr_head_lock_link.h"

namespace gta4_vr_headlock {
namespace A = gta4_vr_armik;

struct Config {
  bool lock = false;          // debug.gta4.vr_head_lock (0 default; RDR1 Config::lock is true)
  float lockMaxCm = 75.f;     // RDR1 :128
  float neckBack = .08f, neckDown = .075f;  // RDR1 :136
  float unfreezeS = .35f;     // RDR1 :144
  float lockBreakCm = 15.f;   // RDR1 :145
  float holdS = .5f, lockKnee = .8f;  // RDR1 :146
  float rampS = .2f;          // RDR1 rampS
};
// RDR1 Frame (:250-253) subset: the world eye point and HMD forward of this frame, the eye's back offset of the camera
// (RDR1: BODY BACK; GTA IV: the camera's own eye-forward offset in front of the head bone would go here).
struct Frame {
  A::Vec3 up{0, 0, 1}, eye{}, headFwd{0, 1, 0};
  float upm = 1.f, eyeBack = .10f;
  bool headNow = false;  // this update has a fresh head sample
};

// RDR1 neckTarget (VrBody.h:913-924), verbatim apart from the types.
inline bool NeckTarget(const Frame& f, A::Vec3 smoothFwd, const Config& c, A::Vec3& out) noexcept {
  const A::Vec3 up = A::Normalize(f.up, {0, 1, 0});
  const A::Vec3 fw = A::Normalize(f.headFwd, {0, 0, 1});
  A::Vec3 hu = up - fw * A::Dot(fw, up);
  if (A::Length(hu) < .1f) {
    hu = smoothFwd - up * A::Dot(smoothFwd, up);
    if (A::Length(hu) < 1e-3f) hu = up;
  }
  hu = A::Normalize(hu, up);
  A::Vec3 heading = fw - up * A::Dot(fw, up);
  if (A::Length(heading) < .1f) {
    heading = smoothFwd - up * A::Dot(smoothFwd, up);
  }
  heading = A::Normalize(heading, {0, 0, 1});
  const float s = std::max(f.upm, 1e-3f);
  const A::Vec3 pivot = f.eye - fw * (c.neckBack * s) - hu * (c.neckDown * s);
  out = pivot + heading * ((c.neckBack - f.eyeBack) * s);
  return A::Finite(out);
}
// RDR1 softLimit (VrBody.h:927-930), verbatim.
inline float SoftLimit(float len, float maxLen, float knee) noexcept {
  if (!(maxLen > 0.f)) return 0.f;
  const float k = std::clamp(knee, 0.f, .99f) * maxLen;
  if (len <= k) return len;
  const float r = maxLen - k;
  return k + r * std::tanh((len - k) / r);
}

struct State {
  float lockWeight = 0.f;
  bool frozen = false, haveTarget = false, haveLockDv = false;
  float unfreezeT = 1.f;
  A::Vec3 frozenRel{}, lastTargetRel{}, lastLockDv{};
  // statistics (RDR1 stats.*)
  uint32_t lockApplied = 0, lockClamped = 0, lockHeld = 0, lockNoPivot = 0, breakByLock = 0;
  float lockLastCm = 0.f;
};
struct LockOut {
  bool apply = false;  // shift every global of the skeleton by delta (ShiftGlobals)
  A::Vec3 delta{};
};
// RDR1 head lock block (VrBody.h:1475-1515) for one update. root = the root bone's world position (RDR1 root.d), animHead
// = the head joint of the animation (after the body yaw; nothing baked: see the header), smoothFwd = the body yaw's
// smoothed forward, gateOpen / headRecent = the body gate and the head sample's age (BodyYawStep::head_recent),
// frozenNow = BodyYawStep::frozen_now, *breakaway = BodyYawState::breakaway (read, set by a break-by-lock, cleared
// without a recent head as RDR1 :1501).
inline LockOut LockStep(State& ik, const Frame& f, A::Vec3 root, A::Vec3 animHead, A::Vec3 smoothFwd, bool gateOpen,
                        bool headRecent, bool frozenNow, bool* breakaway, float dt, const Config& c) {
  LockOut o;
  bool brk = breakaway && *breakaway;
  const A::Vec3 upv = A::Normalize(f.up, {0, 0, 1});
  const float cmPer = 100.f / std::max(f.upm, 1e-3f);
  const bool headNow = f.headNow;
  const bool lockWant = gateOpen && headRecent && c.lock;  // RDR1 also wants f.cameraBody (GTA IV: one camera)
  ik.lockWeight = gta4_vr_armrdr::StepWeight(ik.lockWeight, lockWant, dt, c.rampS);
  A::Vec3 live{};
  const bool haveLive = headNow && NeckTarget(f, smoothFwd, c, live);
  A::Vec3 target{};
  bool haveTarget = false;
  // a real step / lean while frozen (the live target > lockBreakCm from the frozen one) breaks the freeze too
  if (frozenNow && !brk && ik.frozen && haveLive) {
    A::Vec3 dl = live - (root + ik.frozenRel);
    dl = dl - upv * A::Dot(dl, upv);
    if (A::Length(dl) * cmPer > c.lockBreakCm) {
      brk = true;
      ++ik.breakByLock;
    }
  }
  if (frozenNow && !brk && (haveLive || ik.haveTarget)) {
    if (!ik.frozen) {
      ik.frozen = true;
      ik.frozenRel = ik.haveTarget ? ik.lastTargetRel : live - root;
    }
    ik.unfreezeT = 0.f;
    target = root + ik.frozenRel;
    haveTarget = true;
  } else {
    ik.frozen = false;
    if (haveLive) {
      target = live;
      if (ik.unfreezeT < 1.f) {
        ik.unfreezeT = c.unfreezeS > 0.f ? std::min(1.f, ik.unfreezeT + dt / c.unfreezeS) : 1.f;  // blend back to live
        const float t = ik.unfreezeT * ik.unfreezeT * (3.f - 2.f * ik.unfreezeT);
        target = A::Lerp(root + ik.frozenRel, live, t);
      }
      haveTarget = true;
    } else if (ik.haveTarget && headRecent) {  // drop-out: hold
      target = root + ik.lastTargetRel;
      haveTarget = true;
      if (lockWant) ++ik.lockHeld;
    }
  }
  if (haveTarget) {
    ik.lastTargetRel = target - root;
    ik.haveTarget = true;
    A::Vec3 dv = target - animHead;
    dv = dv - upv * A::Dot(dv, upv);
    ik.lastLockDv = dv;
    ik.haveLockDv = true;
  } else if (lockWant) {
    ++ik.lockNoPivot;
  }
  if (!headRecent) {
    ik.haveTarget = false;
    ik.frozen = false;
    ik.unfreezeT = 1.f;
    brk = false;
  }
  if (breakaway) *breakaway = brk;
  if (ik.lockWeight > 0.f && ik.haveLockDv) {  // RDR1: || |bakedT| > 0 (never: nothing baked in GTA IV)
    A::Vec3 wantT = ik.lastLockDv * ik.lockWeight;
    const float maxLen = c.lockMaxCm / cmPer, len = A::Length(wantT);
    if (len > c.lockKnee * maxLen && len > 0.f) {
      wantT = wantT * (SoftLimit(len, maxLen, c.lockKnee) / len);
      ++ik.lockClamped;
    }
    const A::Vec3 delta = wantT;  // - bakedT (0)
    if (A::Length(delta) > 1e-6f * std::max(f.upm, 1e-3f) && A::Finite(delta)) {
      o.apply = true;
      o.delta = delta;
    }
    ++ik.lockApplied;
    ik.lockLastCm = A::Length(wantT) * cmPer;
  }
  return o;
}

// RDR1 :1513 `g[i].d += delta` for every bone, on the guest globals (big-endian rows; rotations, w lanes and locals
// untouched). False = nothing written (bad skeleton / non-finite delta).
inline bool ShiftGlobals(uint8_t* base, const gta4_vr_armrdr::GuestSkel& s, A::Vec3 delta) {
  namespace R = gta4_vr_armrdr;
  if (!A::Finite(delta) || !R::GuestPtr(s.globals) || s.count < 1 || s.count > R::kMaxBones) return false;
  for (int i = 0; i < s.count; ++i) {
    uint8_t* m = R::GlobalAt(base, s, i);
    R::StoreBeF(m + 48, R::BeF(m + 48) + delta.x);
    R::StoreBeF(m + 52, R::BeF(m + 52) + delta.y);
    R::StoreBeF(m + 56, R::BeF(m + 56) + delta.z);
  }
  return true;
}

// ---- Step 7W: the wiring (pure; the glue only reads memory and the link) ------------------------------------------
namespace L = gta4_vr_headlock_link;

// RDR1 warp snap (VrBody.h:1410) on the lock's state: frozen = false, unfreezeT = 1, haveTarget = false, *breakaway =
// false. GTA IV has no teleport: the lean re-latch (the eye jumps back to the head by the old lean) plays its role.
inline void Snap(State& ik, bool* breakaway) {
  ik.frozen = false;
  ik.unfreezeT = 1.f;
  ik.haveTarget = false;
  if (breakaway) *breakaway = false;
}
// Drops the lock's memory (weight, targets, freeze), keeps the statistics.
inline void ResetMemory(State& ik) {
  State fresh;
  fresh.lockApplied = ik.lockApplied;
  fresh.lockClamped = ik.lockClamped;
  fresh.lockHeld = ik.lockHeld;
  fresh.lockNoPivot = ik.lockNoPivot;
  fresh.breakByLock = ik.breakByLock;
  ik = fresh;
}

// Hard refusals (nothing written this update, the lock's memory dropped at once, applied shift 0), except r5 (below).
// r5 (IK2 fix B1): this sub_828D5060 call wrote its globals to another buffer (r5 != *(skeleton+20)), so *(skeleton+20)
// was NOT rebuilt and still holds the last normal update's result WITH the lock's shift (the arm path keeps its ramp
// memory on r5 for the same reason, gta4_vr_arm_rdr.inc). "Not this buffer": nothing written, the memory kept (the next
// normal update continues without a pop), the applied shift kept (WireOut::keep_applied: the drawn globals still carry
// it, the camera's fallback reads must still subtract it), and the skeleton hook does not store this call's (shifted)
// head into g_head_local (gta4_vr_head_lock_link.h KeepHeadLocal).
enum Refuse : int { kRefuseNone = 0, kRefuseR5, kRefusePtr, kRefuseVeh, kRefuseView, kRefuseNan, kRefuseCount };
// Soft refusals (WireOut::wait bits): the first five make this update's sample no head (the target is not recomputed:
// RDR1's hold <= holdS, then the 0.2 s ramp out), the last three close the gate (0.2 s ramp out).
constexpr uint32_t kWaitStale = 1u, kWaitAnchor = 2u, kWaitLocal = 4u, kWaitPos = 8u, kWaitKnock = 16u;
constexpr uint32_t kWaitAxes = 32u, kWaitNeck = 64u, kWaitGate = 128u;
constexpr int kWaitCount = 8;
constexpr uint32_t kWaitNoHead = kWaitStale | kWaitAnchor | kWaitLocal | kWaitPos | kWaitKnock;
constexpr uint32_t kWaitClosed = kWaitAxes | kWaitNeck | kWaitGate;
constexpr int64_t kSampleMaxAgeNs = 100000000;  // 100 ms, as ApplyBodyYaw's head_now

struct WireIn {
  bool on = false;  // g_on: vr_arm_rdr 1 && vr_head_lock 1
  int64_t now_ns = 0;
  bool r5_ok = true;            // r5 == *(skeleton+20) this update
  bool ptr_ok = true;           // globals / head index / anchor readable
  bool vehicle = false;         // the anchor is a vehicle (CAR BODY RIGID owns the body)
  bool external_view = false;   // gta4_vr::ExternalView() (KNOCK-DOWN VIEW: the head is drawn, the camera is outside)
  uint32_t anchor = 0;          // anchor.entity of this update
  A::Vec3 root{};               // anchor.p of this update (the body yaw pivot; the eye is put back on it)
  A::Vec3 anim_head{};          // the head joint's global after the body yaw (RunLock reads it)
  L::Sample sample;             // the camera's last publish
  uint32_t body_gate = 0;       // the camera frame's BodyYawGate bits (gta4_vr_loco::ReadHead().gate)
  // the body yaw of this update (ApplyBodyYaw): ran = its yaw block ran (BodyYawUpdate called)
  bool yaw_ran = false, frozen_now = false;
  A::Vec3 smooth_fwd{0, 1, 0};
  bool* breakaway = nullptr;    // BodyYawState::breakaway
};
struct WireState {
  State lock;
  gta4_vr_bodydip::State dip;   // DIP (BODY UNDER EYE)
  bool dirty = false;           // something to reset when the switch goes off
  int64_t last_ns = 0, last_good_ns = 0;
  bool have_good = false;
  uint32_t relatch = 0;
  bool have_relatch = false;
  // 5 s counters (the glue prints and clears them)
  uint32_t refuse[kRefuseCount] = {};
  uint32_t wait[kWaitCount] = {};
  uint32_t snaps = 0, frozen = 0, updates = 0;
  float max_cm = 0.f;
};
struct WireOut {
  bool apply = false;  // ShiftGlobals(delta) this update
  A::Vec3 delta{};
  Refuse refuse = kRefuseNone;
  uint32_t wait = 0;
  bool snapped = false;
  bool keep_applied = false;  // r5: the globals still carry the previous applied shift (NextApplied)
  float dz = 0.f;             // DIP: the vertical part of delta (m; 0 = BODY UNDER EYE off / ramped out)
};
// The shift the camera must subtract from its fallback reads (gta4_vr_head_lock_link.h SetApplied): the delta only when
// it was really applied, 0 after any refusal.
inline A::Vec3 AppliedShift(const WireOut& o) { return o.apply ? o.delta : A::Vec3{}; }
// What the glue publishes with SetApplied after an update: the previous value on r5 (nothing rebuilt, nothing written),
// AppliedShift otherwise.
inline A::Vec3 NextApplied(const WireOut& o, A::Vec3 prev) { return o.keep_applied ? prev : AppliedShift(o); }

inline WireOut HardRefuse(WireState& ws, Refuse r) {
  ++ws.refuse[r];
  ResetMemory(ws.lock);
  gta4_vr_bodydip::Reset(ws.dip);
  ws.have_good = false;
  WireOut o;
  o.refuse = r;
  return o;
}

// One skeleton update of the wired lock: refusals, the head sample's validity, the gate, the re-latch snap, LockStep.
inline WireOut WireStep(WireState& ws, const WireIn& in, const Config& cfg) {
  WireOut o;
  if (!in.on) {  // OFF: nothing (the glue does not even call; a left-over state is dropped for a clean re-start)
    if (ws.dirty) {
      ResetMemory(ws.lock);
      gta4_vr_bodydip::Reset(ws.dip);
      ws.dirty = ws.have_good = ws.have_relatch = false;
      ws.last_ns = 0;
    }
    return o;
  }
  ws.dirty = true;
  ++ws.updates;
  if (!in.r5_ok) {  // not this buffer (see Refuse): no memory reset, no dt step, applied kept
    ++ws.refuse[kRefuseR5];
    o.refuse = kRefuseR5;
    o.keep_applied = true;
    return o;
  }
  const float dt = ws.last_ns && in.now_ns > ws.last_ns ? std::min(float(double(in.now_ns - ws.last_ns) / 1e9), .1f) : 0.f;
  ws.last_ns = in.now_ns;
  if (!in.ptr_ok) return HardRefuse(ws, kRefusePtr);
  if (in.vehicle) return HardRefuse(ws, kRefuseVeh);
  if (in.external_view) return HardRefuse(ws, kRefuseView);
  const L::Sample& s = in.sample;
  const A::Vec3 eye_rel{s.eye_rel[0], s.eye_rel[1], s.eye_rel[2]};
  const A::Vec3 fwd{s.head_fwd[0], s.head_fwd[1], s.head_fwd[2]};
  if (!A::Finite(in.root) || !A::Finite(in.anim_head) ||
      (s.valid && (!A::Finite(eye_rel) || !A::Finite(fwd) || !std::isfinite(s.eye_back))))
    return HardRefuse(ws, kRefuseNan);
  // The lean re-latch = RDR1's warp snap. The body yaw's own WarpSnap ran at the start of this update (ApplyBodyYaw,
  // RDR1 order: before the yaw block) and cleared its breakaway; the lock snaps its own copy here. RDR1 repeats the snap
  // until a head sampled after the camera's snap arrives (<= 300 ms); here the serial and the re-latched eye come in one
  // publish (one mutex), so one snap is enough (simplification).
  if (s.valid) {
    if (ws.have_relatch && s.relatch != ws.relatch) {
      Snap(ws.lock, nullptr);
      ++ws.snaps;
      o.snapped = true;
    }
    ws.relatch = s.relatch;
    ws.have_relatch = true;
  }
  uint32_t wait = 0;
  const int64_t age = s.ns > 0 && in.now_ns >= s.ns ? in.now_ns - s.ns : INT64_MAX;
  if (!s.valid || age >= kSampleMaxAgeNs) wait |= kWaitStale;
  if (s.valid) {
    if (s.anchor != in.anchor) wait |= kWaitAnchor;
    if (!(s.flags & L::kLocalOk)) wait |= kWaitLocal;  // a fallback head (shifted globals) is never a live target
    if (!(s.flags & L::kTracked)) wait |= kWaitPos;
    if (s.flags & L::kKnock) wait |= kWaitKnock;
    if (!(s.flags & L::kWorldAxes)) wait |= kWaitAxes;
    if (!(s.flags & L::kNeck0)) wait |= kWaitNeck;
  }
  if (gta4_vr_armrdr::ArmGateBits(in.body_gate)) wait |= kWaitGate;
  for (int b = 0; b < kWaitCount; ++b)
    if (wait & (1u << b)) ++ws.wait[b];
  const bool headNow = !(wait & kWaitNoHead);
  const bool gateOpen = s.valid && !(wait & kWaitClosed);
  if (headNow) {
    ws.last_good_ns = in.now_ns;
    ws.have_good = true;
  }
  const bool headRecent = headNow || (ws.have_good && in.now_ns >= ws.last_good_ns &&
                                      double(in.now_ns - ws.last_good_ns) < double(cfg.holdS) * 1e9);
  Frame f;
  f.eye = in.root + eye_rel;
  f.headFwd = fwd;
  f.eyeBack = s.eye_back;
  f.headNow = headNow;
  Config c = cfg;
  c.lock = true;
  const bool frozenNow = in.yaw_ran && in.frozen_now;
  if (frozenNow) ++ws.frozen;
  // IK2 fix B2: RDR1 has ONE headRecent for the yaw block and the lock (VrBody.h:1417); here the lock has its own, so it
  // must not clear the yaw's breakaway when ITS head is missing (RDR1 :1501 clears it only together with the yaw's own
  // head loss, which BodyYawUpdate already handles). The lock reads the yaw's flag and writes back only a break-by-lock.
  const bool yaw_brk_in = in.yaw_ran && in.breakaway && *in.breakaway;
  bool brk = yaw_brk_in;
  const LockOut lo = LockStep(ws.lock, f, in.root, in.anim_head, in.yaw_ran ? in.smooth_fwd : fwd, gateOpen, headRecent,
                              frozenNow, in.yaw_ran ? &brk : nullptr, dt, c);
  if (in.yaw_ran && in.breakaway && brk && !yaw_brk_in) *in.breakaway = true;
  if (lo.apply && !A::Finite(lo.delta)) return HardRefuse(ws, kRefuseNan);
  o.apply = lo.apply;
  o.delta = lo.delta;
  {  // DIP (gta4_vr_body_dip_logic.h): BODY UNDER EYE, the vertical shift (RDR1 ride steady on foot) on top of the
     // horizontal lock (lo.delta has no Z: RDR1 :1499). Same gate as the lock (gateOpen && headRecent), its own 0.2 s
     // ramp; the raw height = the animated head joint above the anchor before any shift of this update.
    gta4_vr_bodydip::In di;
    di.want = gateOpen && headRecent;
    di.on = s.valid && s.dip_on;
    di.steady_up = s.steady_up;
    di.head_ok = true;  // anim_head / root were checked finite above
    di.raw_up = A::Dot(in.anim_head - in.root, A::Vec3{0, 0, 1});
    di.dt = dt;
    di.max_m = s.dip_max;
    const float dz = gta4_vr_bodydip::Step(ws.dip, di);
    if (!std::isfinite(dz)) return HardRefuse(ws, kRefuseNan);
    if (dz != 0.f) {
      o.delta.z += dz;
      o.apply = true;
    }
    o.dz = dz;
  }
  o.wait = wait;
  if (o.apply) ws.max_cm = std::max(ws.max_cm, A::Length(o.delta) * 100.f);
  return o;
}

// The skeleton hook's whole lock step on guest memory: s = this update's skeleton (nullptr when unreadable), head = the
// head bone index. Reads the animated head, runs WireStep, shifts every global. A failed shift = nothing written (nan).
inline WireOut RunLock(uint8_t* base, const gta4_vr_armrdr::GuestSkel* s, int head, WireState& ws, WireIn in,
                       const Config& c) {
  namespace R = gta4_vr_armrdr;
  if (in.on && in.r5_ok && in.ptr_ok) {
    if (!s || head < 0 || head >= s->count || !R::GuestPtr(s->globals)) in.ptr_ok = false;
    else in.anim_head = R::LoadMat34BE(R::GlobalAt(base, *s, head)).d;
  }
  WireOut o = WireStep(ws, in, c);
  if (o.apply && !ShiftGlobals(base, *s, o.delta)) {
    ++ws.refuse[kRefuseNan];
    ResetMemory(ws.lock);
    ws.have_good = false;
    o.apply = false;
    o.refuse = kRefuseNan;
  }
  return o;
}

}  // namespace gta4_vr_headlock
