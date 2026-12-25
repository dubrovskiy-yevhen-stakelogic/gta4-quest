// Step 7W: the RDR1 head lock wired into the player's skeleton update. Included by gta4_vr_ik.cpp INSIDE its anonymous
// namespace, right after ApplyBodyYaw (uses g_yaw_state / g_yaw_step / g_yaw_ran, g_armrdr, ArmRdrLogSummary). Logic:
// gta4_vr_head_lock.h (RunLock = WireStep + LockStep + ShiftGlobals), link: gta4_vr_head_lock_link.h (the camera's eye
// sample, the applied shift).
//
// Switch: debug.gta4.vr_head_lock 0 / 1 (unset since EYE = ON with the VR menu CAMERA BODY, RDR1 lockWant cameraBody;
// OFF with CAMERA HEAD), acts only with the RDR1 arm IK on (vr_arm_rdr 1 / menu ARM IK = RDR1); ReadArmRdrSettings
// writes gta4_vr_headlock_link::g_on. OFF: ArmRdrHeadLock returns at its first test (after one clean-up of a state left
// from ON), the camera publishes / subtracts nothing, ApplyBodyYaw snaps nothing.
// Hard refusals (nothing written, memory dropped, applied 0): ptr, veh, view, nan. r5 (this call wrote another buffer):
// nothing written, memory and applied shift kept, StoreHeadLocal keeps the previous head (fix B1, gta4_vr_head_lock.h
// Refuse). Soft: stale, anchor, local, pos,
// knock (no head this update: RDR1 hold <= 0.5 s, then 0.2 s ramp out), axes, neck, gate (gate closed: ramp out).
// DIP: the same shift carries BODY UNDER EYE's vertical part (gta4_vr_body_dip_logic.h; the camera's Sample::dip_on /
// steady_up), logged by DipMeterAndLog (GTA4VR "body dip", 5 s).

namespace headlock = gta4_vr_headlock;
namespace hllink = gta4_vr_headlock_link;

struct HeadLockGlue {
  headlock::WireState ws;
  uint32_t yaw_relatch = 0;  // the lean re-latch serial the body yaw last saw (its WarpSnap)
  bool yaw_have = false;
  uint32_t yaw_snaps = 0;    // 5 s
  float w = 0.f, cm = 0.f;   // the last update's weight / shift
};
HeadLockGlue g_hlock;  // skeleton hook of the player only

// DIP (gta4_vr_body_dip_logic.h, BODY UNDER EYE): the 5 s proof line, tag GTA4VR (skeleton hook thread): body dip: on
//   1 w 1.00 steady 65.2 cm | dz min 0.0 max 6.1 cm | neck below eye raw min 18.0 max 25.9 mean 21.0, drawn min 18.0
//   max 18.6 mean 18.3 cm (n 300) | applied 300 limited 0 held 0 | skipped 0
// raw = the clip's neck joint below the eye (no vertical shift), drawn = after the shift (what the player sees).
// Walking with the row ON: raw spans several cm, drawn ~1 cm. Row OFF (or CAMERA HEAD): on 0, dz 0, drawn == raw.
struct DipGlue {
  gta4_vr_bodydip::Meter meter;
  uint32_t skipped = 0;          // updates without a neck / eye reading (r5, unreadable skeleton, no sample)
  int64_t next_ns = 0;
  bool last_on = false;
  float last_steady = 0.f;
};
DipGlue g_dip;  // skeleton hook of the player only
void DipMeterAndLog(uint8_t* base, const gta4_vr_armrdr::GuestSkel* s, const headlock::WireIn& in,
                    const headlock::WireOut& o, int64_t now_ns) {
  namespace R = gta4_vr_armrdr;
  const int32_t neck = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkNeck].load(std::memory_order_relaxed);
  const hllink::Sample& sm = in.sample;
  g_dip.last_on = sm.valid && sm.dip_on;
  g_dip.last_steady = sm.steady_up;
  if (s && in.r5_ok && in.ptr_ok && neck >= 0 && neck < s->count && R::GuestPtr(s->globals) && sm.valid &&
      sm.anchor == in.anchor) {
    const float neck_z = R::LoadMat34BE(R::GlobalAt(base, *s, neck)).d.z;  // drawn: after ShiftGlobals
    g_dip.meter.Step(in.root.z + sm.eye_rel[2], neck_z, o.apply ? o.delta.z : 0.f);
  } else {
    ++g_dip.skipped;
  }
  if (g_dip.next_ns == 0) g_dip.next_ns = now_ns + 5000000000LL;
  if (now_ns < g_dip.next_ns) return;
  g_dip.next_ns = now_ns + 5000000000LL;
  const gta4_vr_bodydip::Meter& m = g_dip.meter;
  gta4_vr_bodydip::State& d = g_hlock.ws.dip;
  if (m.frames || g_dip.last_on || d.applied) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4VR",
                        "body dip: on %d w %.2f steady %.1f cm | dz min %.1f max %.1f cm | neck below eye raw min %.1f "
                        "max %.1f mean %.1f, drawn min %.1f max %.1f mean %.1f cm (n %u) | applied %u limited %u held %u "
                        "| skipped %u",
                        int(g_dip.last_on), d.weight, g_dip.last_steady * 100.f, m.dz.Lo(), m.dz.Hi(), m.raw.Lo(),
                        m.raw.Hi(), m.raw.Mean(), m.drawn.Lo(), m.drawn.Hi(), m.drawn.Mean(), m.frames, d.applied,
                        d.limited, d.held, g_dip.skipped);
  }
  g_dip.meter.Reset();
  g_dip.skipped = 0;
  d.applied = d.limited = d.held = 0;
}

int64_t HeadLockNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// From ApplyBodyYaw before its yaw block, head lock ON only: RDR1's warp snap of the yaw state on a new lean re-latch.
void HeadLockYawSnap(gta4_vr_body::BodyYawState& st) {
  const hllink::Sample s = hllink::Read();
  if (!s.valid) return;
  if (g_hlock.yaw_have && s.relatch != g_hlock.yaw_relatch) {
    gta4_vr_body::WarpSnap(st);
    ++g_hlock.yaw_snaps;
  }
  g_hlock.yaw_relatch = s.relatch;
  g_hlock.yaw_have = true;
}

// From StoreHeadLocal's start (fix B1): true = keep the previous g_head_local (this call's *(skeleton+20) was not rebuilt
// and still carries the applied shift). Lock off: one atomic load, false.
bool HeadLockKeepsHeadLocal(uint8_t* base, uint32_t skeleton) {
  if (!hllink::g_on.load(std::memory_order_relaxed)) return false;
  const ArmRdrState& st = g_armrdr;
  const bool r5_mismatch = st.r5_skeleton == skeleton && st.r5 != Load32(base + skeleton + 20);
  float a[3];
  hllink::GetApplied(a);
  return hllink::KeepHeadLocal(true, r5_mismatch, a);
}

void ArmRdrLockLog(char* out, size_t n) {
  out[0] = 0;
  headlock::WireState& ws = g_hlock.ws;
  const bool on = hllink::g_on.load(std::memory_order_relaxed);
  if (!on && ws.updates == 0 && g_hlock.yaw_snaps == 0) {
    hllink::g_sub.store(0, std::memory_order_relaxed);  // N11: nothing carried into the next ON window
    return;
  }
  const headlock::State& l = ws.lock;
  std::snprintf(out, n, GTA4_ARM_LOCK_FMT,  // gta4_vr_arm_log.h (its own GTA4Arm line)
                g_hlock.w, g_hlock.cm, ws.max_cm, l.lockApplied, l.lockClamped, l.lockHeld, l.lockNoPivot, l.breakByLock,
                ws.snaps, g_hlock.yaw_snaps, ws.frozen, hllink::g_sub.exchange(0, std::memory_order_relaxed), ws.updates,
                ws.refuse[headlock::kRefuseR5], ws.refuse[headlock::kRefusePtr], ws.refuse[headlock::kRefuseVeh],
                ws.refuse[headlock::kRefuseView], ws.refuse[headlock::kRefuseNan], ws.wait[0], ws.wait[1], ws.wait[2],
                ws.wait[3], ws.wait[4], ws.wait[5], ws.wait[6], ws.wait[7]);
  ws.lock.lockApplied = ws.lock.lockClamped = ws.lock.lockHeld = ws.lock.lockNoPivot = ws.lock.breakByLock = 0;
  for (uint32_t& v : ws.refuse) v = 0;
  for (uint32_t& v : ws.wait) v = 0;
  ws.snaps = ws.frozen = ws.updates = 0;
  ws.max_cm = 0.f;
  g_hlock.yaw_snaps = 0;
}

// sub_828D5060 of the player, between StoreHeadLocal (the camera's head point, unshifted) and the wheel fit / arm IK
// (RDR1 order: yaw, lock, then the arms from the shifted shoulders, VrBody.h:1465-1521 / :1618+).
void ArmRdrHeadLock(uint8_t* base, uint32_t skeleton) {
  if (!hllink::g_on.load(std::memory_order_relaxed)) {
    if (g_hlock.ws.dirty) {  // switched off: drop the state once, nothing applied any more
      headlock::WireStep(g_hlock.ws, headlock::WireIn{}, headlock::Config{});
      const float zero[3] = {0.f, 0.f, 0.f};
      hllink::SetApplied(zero);
      g_hlock.yaw_have = false;
      g_hlock.w = g_hlock.cm = 0.f;
    }
    return;
  }
  using namespace gta4_quest_vr;
  ArmRdrState& st = g_armrdr;
  headlock::WireIn in;
  in.on = true;
  in.now_ns = HeadLockNowNs();
  armrdr::GuestSkel s;
  const char* why = "";
  bool skel_ok = false;
  if (st.r5_skeleton != skeleton) {
    in.ptr_ok = false;
  } else if (!armrdr::ReadGuestSkel(base, skeleton, st.r5, &s, &why)) {
    if (std::strcmp(why, "R5") == 0) in.r5_ok = false;
    else in.ptr_ok = false;
  } else {
    skel_ok = true;
  }
  const int32_t head = g_ik_index[kIkHead].load(std::memory_order_relaxed);
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  Anchor anchor;
  if (!ped || !PlayerAnchor(base, ped, &anchor)) {
    in.ptr_ok = false;
  } else {
    in.vehicle = anchor.vehicle;
    in.anchor = anchor.entity;
    in.root = {anchor.p[0], anchor.p[1], anchor.p[2]};
  }
  in.external_view = gta4_vr::ExternalView();
  in.sample = hllink::Read();
  in.body_gate = gta4_vr_loco::ReadHead().gate;
  in.yaw_ran = g_yaw_ran;
  in.frozen_now = g_yaw_step.frozen_now;
  in.smooth_fwd = {g_yaw_state.smooth_fwd.x, g_yaw_state.smooth_fwd.y, g_yaw_state.smooth_fwd.z};
  in.breakaway = &g_yaw_state.breakaway;
  const headlock::WireOut o = headlock::RunLock(base, skel_ok ? &s : nullptr, head, g_hlock.ws, in, headlock::Config{});
  DipMeterAndLog(base, skel_ok ? &s : nullptr, in, o, in.now_ns);  // DIP: the GTA4VR "body dip" line
  float prev[3];
  hllink::GetApplied(prev);
  const gta4_vr_armik::Vec3 ap = headlock::NextApplied(o, {prev[0], prev[1], prev[2]});  // r5: the previous shift
  const float a[3] = {ap.x, ap.y, ap.z};
  hllink::SetApplied(a);
  g_hlock.w = g_hlock.ws.lock.lockWeight;
  g_hlock.cm = gta4_vr_armik::Length(ap) * 100.f;
  ArmRdrLogSummary(st, ArmRdrNowMs());
}
