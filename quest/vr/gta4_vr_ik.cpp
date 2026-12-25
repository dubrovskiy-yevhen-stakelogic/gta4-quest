// VR arm IK. The player's crSkeleton world matrices (+20, 64 bytes per bone)
// are final after sub_828D5060 (crSkeleton update, called by sub_8285D368 after
// the camera; found with the write watch below): a post-hook there solves both
// arms (two-bone IK, elbow down/out, hand and fingers rigid to the controller).
// The Touch grip poses come from the camera hook (gta4_vr_camera.cpp) in game
// world space; the skeleton and bone indices from the cheats tick. VR menu
// WORLD AND HUD > VR HANDS; first person only.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>

#include <mutex>

#include <dlfcn.h>
#include <pthread.h>  // IK4 hook B: the bracket slots' stack bounds (ik_test 24 frame walk)
#include <signal.h>
#include <sys/mman.h>
#include <sys/system_properties.h>
#include <ucontext.h>
#include <unistd.h>

#include <android/log.h>

#include "xr_cutscene_logic.h"  // VR-HUD3: quest_cutscene::g_fp_player (HideHead)
#include "gta4_init.h"
#include "gta4_vr_car_phone.h"
#include "gta4_vr_guest_call.h"
#include "gta4_vr_arm_aim.h"      // Derived wrist, RelTracker, the wrist pattern (all OFF by default)
#include "gta4_vr_arm_body.h"   // RDR1 arm IK (pure glue + RDR1 VrArmIk.h)
#include "gta4_vr_arm_log.h"    // The GTA4Arm summary line formats (one line per optional group)
#include "gta4_vr_arm_support.h"  //  / 8G: SupportGate, 8B target, two-hand bend (OFF by default)
#include "gta4_vr_arm_state.h"  // Weapon / switch shared with the cheats tick
#include "gta4_vr_arm_wprobe.h"  // WP: weapon / aim probe (debug.gta4.vr_arm_wprobe, log only)
#include "gta4_vr_arm_wfollow.h"  // The weapon follows our wrist (debug.gta4.vr_arm_wfollow, default 0)
#include "gta4_vr_arm_hookb.h"    // IK4 hook B: re-assert after the game's IK + writer census (vr_arm_hookb, default 0)
#include "gta4_vr_aim_arm_menu.h"  // IK4 hook B: VR menu AIM ARM (GAME default) vs the hook B / wfollow props
#include "gta4_vr_scope_gun.h"  // the sniper rifle as drawn, for the scope lens
#include "gta4_vr_weapon.h"  // C2 WEAPON AIM (GAME default): step 6 + AIM ARM under RDR1, the measured barrel axis
#include "gta4_vr_body_logic.h"
#include "gta4_vr_car_rigid.h"  // CAR BODY RIGID (VR menu car_rigid, default OFF)
#include "gta4_vr_hands_car.h"  // HCAR: free hands stop on cars / peds, the held door handle (gta4_vr_hands.cpp)
#include "gta4_vr_climb.h"  // CLIMB BY HAND: HandsFree
#include "gta4_vr_drive_hands_logic.h"
#include "gta4_vr_head_hide_logic.h"  // OldPathCollapses
#include "gta4_vr_head_lock.h"        // Step 7W: RDR1 head lock (debug.gta4.vr_head_lock, default 0)
#include "gta4_vr_view_mode.h"        // ExternalView (head drawn)
#include "gta4_vr_head_show.h"        // C3: HeadDrawn (+ HEAD SHOW), HEAD SHADOW save around the collapse
void Gta4VrHeadHideNotePlayerUpdate(uint8_t* base, uint32_t skeleton);  // gta4_vr_head_hide.cpp
#include "gta4_vr_loco.h"  // LOCO-BACKWARD: the body yaw settings, gate and head sample (camera hook)
#include "gta4_vr_player.h"
#include "quest_head.h"  // HEAD-HIDE H0: quest_xr::Sticks (the audit burst triggers)
#include "quest_menu.h"

void Gta4VrDriveSkeleton(uint8_t* base, uint32_t skeleton);  // gta4_vr_drive.cpp (wheel fit)
// gta4_vr_drive.cpp (free hands in the car); *handover: the game's clip takes the arms (enter / exit / drive-by).
bool Gta4VrDriveFreeHands(gta4_vr_drive::FreeHandsIk* out, bool* handover);

// C2 WEAPON AIM (gta4_vr_weapon.cpp): the barrel axis of the player's held weapon (RDR1 only, 250 ms).
void Gta4VrWeaponMeasureBore(PPCContext& ctx, uint8_t* base, uint32_t ped, uint32_t obj);

namespace {

float LoadF(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreF(uint8_t* p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
uint32_t Load32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

// setprop debug.gta4.ik_test 4: the player's right hand at head height after
// the skeleton update (timing check); 20: write watch (see below).
int TestMode() {
  static std::atomic<int64_t> next{0};
  static std::atomic<int> mode{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 1000, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    mode.store(__system_property_get("debug.gta4.ik_test", text) > 0 ? std::atoi(text) : 0,
               std::memory_order_relaxed);
  }
  return mode.load(std::memory_order_relaxed);
}

std::atomic<uint32_t> g_hits[5];

void AfterSkeletonWrite(uint8_t* base, uint32_t skeleton, int hook) {
  using namespace gta4_quest_vr;
  if (!skeleton || skeleton != g_player_skeleton.load(std::memory_order_relaxed)) return;
  g_hits[hook].fetch_add(1, std::memory_order_relaxed);
  if (TestMode() != hook) return;
  const int32_t head = g_ik_index[kIkHead].load(std::memory_order_relaxed);
  const int32_t hand = g_ik_index[kIkRHand].load(std::memory_order_relaxed);
  if (head < 0 || hand < 0) return;
  const uint32_t globals = Load32(base + skeleton + 20);
  StoreF(base + globals + uint32_t(hand) * 64 + 56, LoadF(base + globals + uint32_t(head) * 64 + 56));
}

// ---- VR arm IK -------------------------------------------------------------------
// Vector / rotation math: gta4_vr_body_logic.h (host-tested, quest/vr/tests/vr_body_tests.cpp).
using V3 = gta4_vr_body::V;
using M3 = gta4_vr_body::M;
using gta4_vr_body::Cross;
using gta4_vr_body::Dot;
using gta4_vr_body::FrameToFrame;
using gta4_vr_body::Length;
using gta4_vr_body::Normalize;
using gta4_vr_body::RotationBetween;
V3 FromArray(const float v[3]) { return {v[0], v[1], v[2]}; }

// Switches, read every 500 ms:
//   debug.gta4.vr_grip     1 (default) OpenXR grip -> hand per spec / RDR1 | 0 (knuckles along the handle: hand
//                          pitched up ~45 deg, wrist 5 cm low)
//   debug.gta4.vr_ik_pole 1 (default) elbow pole in the body (shoulder line) basis, RDR1 weights | 0 (view right)
//   debug.gta4.vr_ik_solver 1 hinge-frame upper arm swing (elbow bends about its own hinge) | 0 (default)
//   debug.gta4.vr_ik_roll <percent> of the hand twist moved into the forearm roll bone (RDR1 50) | 0 (default)
struct IkSettings {
  int grip = 1, pole = 1, solver = 0;
  float roll = 0.0f;
};
float IkProp(const char* name, float fallback) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::strtof(text, nullptr) : fallback;
}
IkSettings ReadIkSettings() {
  static std::atomic<int64_t> next{0};
  static std::atomic<int> grip{1}, pole{1}, solver{0};
  static std::atomic<float> roll{0.0f};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 500, std::memory_order_relaxed);
    grip.store(int(IkProp("debug.gta4.vr_grip", 1.0f)), std::memory_order_relaxed);
    pole.store(int(IkProp("debug.gta4.vr_ik_pole", 1.0f)), std::memory_order_relaxed);
    solver.store(int(IkProp("debug.gta4.vr_ik_solver", 0.0f)), std::memory_order_relaxed);
    roll.store(std::clamp(IkProp("debug.gta4.vr_ik_roll", 0.0f), 0.0f, 100.0f) * 0.01f,
               std::memory_order_relaxed);
  }
  IkSettings s;
  s.grip = grip.load(std::memory_order_relaxed);
  s.pole = pole.load(std::memory_order_relaxed);
  s.solver = solver.load(std::memory_order_relaxed);
  s.roll = roll.load(std::memory_order_relaxed);
  return s;
}

V3 BonePos(const uint8_t* base, uint32_t globals, int32_t index) {
  const uint8_t* m = base + globals + uint32_t(index) * 64;
  return {LoadF(m + 48), LoadF(m + 52), LoadF(m + 56)};
}
// Rotates a bone's world matrix by R about point P.
void RotateBone(uint8_t* base, uint32_t globals, int32_t index, const M3& r, V3 p) {
  uint8_t* m = base + globals + uint32_t(index) * 64;
  for (int row = 0; row < 3; ++row) {
    const V3 axis{LoadF(m + row * 16), LoadF(m + row * 16 + 4), LoadF(m + row * 16 + 8)};
    const V3 rotated = r * axis;
    StoreF(m + row * 16, rotated.x);
    StoreF(m + row * 16 + 4, rotated.y);
    StoreF(m + row * 16 + 8, rotated.z);
  }
  const V3 pos = p + r * (BonePos(base, globals, index) - p);
  StoreF(m + 48, pos.x);
  StoreF(m + 52, pos.y);
  StoreF(m + 56, pos.z);
}

std::atomic<uint32_t> g_ik_applied{0};
// GTA4Body log (camera hook, once a second): per arm (left, right) the wanted shoulder -> wrist target distance, the
// arm length a + b and how far the target was out of reach (cm), the last solve.
std::atomic<float> g_ik_stat[2][3];
// vr_ik_solver 1: the last good elbow hinge per arm in the upper arm bone's frame (skeleton update thread only).
float g_hinge_local[2][3] = {};
bool g_hinge_valid[2] = {false, false};
uint32_t g_hinge_skeleton = 0;

V3 BoneRow(const uint8_t* base, uint32_t globals, int32_t index, int row) {
  const uint8_t* m = base + globals + uint32_t(index) * 64 + uint32_t(row) * 16;
  return {LoadF(m), LoadF(m + 4), LoadF(m + 8)};
}

// ---- Free hands in the car -------------------------
// Per arm for the GTA4Wheel log: 0 animated (the game's arm), 1 the controller, 2 on the rim from the clip's own hand,
// 3 on the rim synthetic, 4 on the rim the design's literal target, 5 on the rim in the literal SA / GT2 socket frame,
// 6 on the rim from the model's neutral clip hand; and how open the hand was (0..1).
std::atomic<int> g_car_mode[2];
std::atomic<float> g_car_open[2];
// (log): the arm weight, the clip gate, max |visible - solver| of a held hand (deg, reset on read), updates on the held
// / fading pose, updates with the clip's hand off the wheel.
std::atomic<float> g_car_w[2];
std::atomic<int> g_car_clip[2];
std::atomic<float> g_car_div[2];
std::atomic<uint32_t> g_car_hold{0};
std::atomic<uint32_t> g_car_clipoff[2];
// (GTA4Wheel sock= / sockdev= / twist=): the held hand's drawn clock angle (deg, NAN = none since the last read), max
// |drawn - the player's own hand clock angle| and max |hand twist about the forearm| (deg) since the last read.
std::atomic<float> g_car_sock[2] = {NAN, NAN};
std::atomic<float> g_car_sockdev[2];
std::atomic<float> g_car_twist[2];
void StoreMaxAbs(std::atomic<float>& a, float v) {
  v = std::fabs(v);
  if (std::isfinite(v) && v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed);
}
// Skeleton update thread only: the controller <-> rim blend per arm, the last rim angle (for the release ramp).
gta4_vr_drive::HandBlend g_rim_blend[2];
float g_rim_last_cw[2] = {0.0f, 0.0f};
std::chrono::steady_clock::time_point g_car_last{};
// the animated <-> IK arm weight, the last published free hands state (kept for the grace / fade after the publish
// stopped), the last solved hand target and grip +X in the VEHICLE frame (held and faded out with the car).
gta4_vr_drive::ArmWeight g_arm_w[2];
gta4_vr_drive::FreeHandsIk g_car_cfg;
bool g_car_cfg_ok = false;
gta4_vr_body::GripHand g_last_local[2];
V3 g_last_cx_local[2];
float g_last_open[2] = {0.0f, 0.0f};
int g_last_mode[2] = {0, 0};
bool g_last_ok[2] = {false, false};
// the clip's hand on the wheel per arm; the held hand on the visible wheel.
gta4_vr_drive::ClipGate g_clip[2];
gta4_vr_drive::RimFollow g_follow[2];
float g_rim_draw_cw[2] = {0.0f, 0.0f};

void ResetCarArms() {
  for (int arm = 0; arm < 2; ++arm) {
    g_arm_w[arm].Reset();
    g_rim_blend[arm].w = 0.0f;
    g_last_ok[arm] = false;
    g_follow[arm] = gta4_vr_drive::RimFollow{};
    g_clip[arm].on = true;
  }
}

V3 FromLocal(const gta4_quest_vr::Anchor& a, V3 v) {
  return {a.p[0] + a.r[0] * v.x + a.f[0] * v.y + a.u[0] * v.z, a.p[1] + a.r[1] * v.x + a.f[1] * v.y + a.u[1] * v.z,
          a.p[2] + a.r[2] * v.x + a.f[2] * v.y + a.u[2] * v.z};
}
V3 FromLocalDir(const gta4_quest_vr::Anchor& a, V3 v) {
  return {a.r[0] * v.x + a.f[0] * v.y + a.u[0] * v.z, a.r[1] * v.x + a.f[1] * v.y + a.u[1] * v.z,
          a.r[2] * v.x + a.f[2] * v.y + a.u[2] * v.z};
}
V3 ToLocalDir(const gta4_quest_vr::Anchor& a, V3 d) {
  return {d.x * a.r[0] + d.y * a.r[1] + d.z * a.r[2], d.x * a.f[0] + d.y * a.f[1] + d.z * a.f[2],
          d.x * a.u[0] + d.y * a.u[1] + d.z * a.u[2]};
}
V3 ToLocalPos(const gta4_quest_vr::Anchor& a, V3 w) {
  return ToLocalDir(a, {w.x - a.p[0], w.y - a.p[1], w.z - a.p[2]});
}
gta4_vr_drive::Wheel WheelToWorld(const gta4_quest_vr::Anchor& a, const gta4_vr_drive::Wheel& w) {
  gta4_vr_drive::Wheel o = w;
  o.c = FromLocal(a, w.c);
  o.axis = Normalize(FromLocalDir(a, w.axis), w.axis);
  o.right = Normalize(FromLocalDir(a, w.right), w.right);
  o.up = Normalize(FromLocalDir(a, w.up), w.up);
  return o;
}

// Opens the hand's fingers from the clip's pose by t (gta4_vr_drive_hands_logic.h RelaxFinger; the thumb from its
// second joint). finger: the 15 finger bones (thumb, index, middle, ring, little; proximal -> distal).
void OpenHand(uint8_t* base, uint32_t globals, const int32_t finger[], V3 wrist, float t) {
  for (int f = 0; f < 5; ++f) {
    const int32_t chain[3] = {finger[3 * f], finger[3 * f + 1], finger[3 * f + 2]};
    const V3 p0 = BonePos(base, globals, chain[0]), p1 = BonePos(base, globals, chain[1]),
             p2 = BonePos(base, globals, chain[2]);
    const V3 rows1[3] = {BoneRow(base, globals, chain[1], 0), BoneRow(base, globals, chain[1], 1),
                         BoneRow(base, globals, chain[1], 2)};
    const V3 rows2[3] = {BoneRow(base, globals, chain[2], 0), BoneRow(base, globals, chain[2], 1),
                         BoneRow(base, globals, chain[2], 2)};
    const V3 tip = gta4_vr_drive::TipDir(p2 - p1, rows1, rows2);
    const gta4_vr_drive::FingerRelax o = gta4_vr_drive::RelaxFinger(p0 - wrist, p0, p1, p2, tip, t, f == 0 ? 1 : 0);
    for (int k = 0; k < 3; ++k)
      for (int j = k; j < 3; ++j) RotateBone(base, globals, chain[j], o.r[k], o.pivot[k]);
  }
}

#include "gta4_vr_arm_rdr.inc"  // RDR1 arm / hand / finger IK (ArmRdrBeforeUpdate, ArmRdrFoot, ArmRdrCar; menu ARM IK)

// Two-bone arm IK on the world matrices, right after the skeleton update:
// shoulder (upper arm bone) fixed, elbow bent towards the pole, the wrist (hand
// bone) on the controller's wrist point, the hand and fingers turned onto the
// controller's hand frame (switches: ReadIkSettings above).
void ApplyArmIk(uint8_t* base, uint32_t skeleton) {
  using namespace gta4_quest_vr;
  // VR HANDS OFF / ON FOOT (default: in a vehicle the game's arms keep the steering wheel) / ALWAYS.
  // ON FOOT / ALWAYS with VR DRIVE WHEEL while driving a car (gta4_vr_drive.cpp FreeHandsIk, debug.gta4.
  // vr_drive_free_hands 1): the arms follow the controllers (free hands); a hand holding the rim sits on the rim at its
  // grab angle (the wheel's turn included), closed; a free hand is opened from the clip's fist. VR HANDS OFF, VR DRIVE
  // OFF or vr_drive_free_hands 0: exactly the earlier behaviour (the game's arms on the wheel).
  // An arm blends between the clip and the IK (ArmWeight: 120 ms, 100 ms hold of the last pose on a dropout), an arm
  // whose clip hand is off the wheel stays the clip's (ClipGate), a held hand turns with the visible wheel (RimFollow).
  // WHEEL-HANDS: a held hand is drawn at the GT2 / VC / SA socket (9 / 3 o'clock turned by the solver's wheel angle,
  // one angle for both hands; vr_drive_rim_socket 0) in the literal SA / GT2 anatomical frame (vr_drive_rim_pose 3);
  // RimFollow is off (vr_drive_rim_follow 0); a HELD arm is exempt from ClipGate (vr_drive_clip_gate 1); in the car the
  // arm IK uses RDR1's target-hand pole, FrameXY hinge and roll share 0.5 (vr_drive_ik_solver / _ik_roll /
  // _pole_target). On foot nothing changes.
  // log: an arm not solved this update reads -1 (not the last on-foot solve).
  for (int arm = 0; arm < 2; ++arm) {
    for (int i = 0; i < 3; ++i) g_ik_stat[arm][i].store(-1.0f, std::memory_order_relaxed);
    g_car_mode[arm].store(0, std::memory_order_relaxed);
    g_car_open[arm].store(0.0f, std::memory_order_relaxed);
    g_car_w[arm].store(0.0f, std::memory_order_relaxed);
    g_car_clip[arm].store(1, std::memory_order_relaxed);
  }
  const int hands_mode = quest_xr::menu::Setting("vr_hands", 1);
  if (hands_mode == 0) ResetCarArms();
  // (A first-person dropout keeps the arm weights: the free hands come back where they were.)
  if (hands_mode == 0 || !g_first_person.load(std::memory_order_relaxed)) return;
  // The car's frame of THIS skeleton update: the controller poses and the wheel (vehicle-local from the camera hook) are
  // put on it, so the arms do not trail the car by speed x the camera -> skeleton delay.
  // After the publish stops (car_hands lost: stale > 250 ms, no control, first person lost in the camera hook, not
  // seated, drive-by) the arms are not snapped to the clip: `car_path` stays while an arm weight is above 0 and the
  // player is still anchored to the same vehicle; each arm holds its last pose for arm_grace_s, then blends back.
  gta4_vr_drive::FreeHandsIk fresh;
  bool handover = false;
  const bool fresh_ok = Gta4VrDriveFreeHands(&fresh, &handover);
  if (fresh_ok) {
    g_car_cfg = fresh;
    g_car_cfg_ok = true;
  }
  const bool live = g_arm_w[0].w > 0.0f || g_arm_w[1].w > 0.0f;
  Anchor anchor;
  const bool anchored = (fresh_ok || (live && g_car_cfg_ok)) &&
                        PlayerAnchor(base, PedPointer(base, g_player_ped.load(std::memory_order_relaxed)), &anchor) &&
                        anchor.vehicle && anchor.entity == g_car_cfg.vehicle;
  const bool car_hands = fresh_ok && anchored;
  const bool car_path = anchored && (car_hands || live);
  const auto now = std::chrono::steady_clock::now();
  const float car_dt = std::clamp(std::chrono::duration<float>(now - g_car_last).count(), 0.0f, 0.1f);
  g_car_last = now;
  if (!car_path) ResetCarArms();  // out of the car / another vehicle: no pose to blend from
  // VR bug 1: knocked down (ragdoll, get-up, the knock view + hold) = the arms are the animation's: the RDR path ramps
  // them out and the classic path does not run (vr_arm_knock 0: knock_bits 0, as before).
  const int64_t knock_now = ArmRdrNowMs();
  const uint32_t knock_bits = car_path ? 0u : ArmKnockRelease(base, knock_now);
  if (hands_mode == 1 && !FootOrSwimVr() && !car_path) return;
  if (!car_path) {
    const bool rdr = ArmRdrFoot(base, skeleton, hands_mode, knock_bits);  // RDR1 arm IK (OFF / refused: false)
    if (knock_bits) ArmKnockAfterRdr(knock_now);
    if (rdr) return;
    if (knock_bits) {  // VR bug 1: no classic on-foot solve while released (ALWAYS mode, RDR off or refused)
      ++g_arm_knock.classic;
      return;
    }
  }
  const gta4_vr_drive::FreeHandsIk& car = g_car_cfg;  // this update's publish, or the last one while fading
  VrHands hands;
  {
    std::lock_guard<std::mutex> lock(g_hands_mutex);
    hands = g_hands;
  }
  gta4_vr_drive::Wheel wheel;
  if (car_path) {
    for (int arm = 0; arm < 2; ++arm) {
      // Only this update's vehicle-local poses (never the world poses of g_hands in the car).
      hands.valid[arm] = car_hands && car.pose_ok[arm];
      if (!hands.valid[arm]) continue;
      const V3 p = FromLocal(anchor, car.pos[arm]), x = FromLocalDir(anchor, car.x[arm]),
               y = FromLocalDir(anchor, car.y[arm]), z = FromLocalDir(anchor, car.z[arm]);
      const V3 src[4] = {p, x, y, z};
      float* dst[4] = {hands.pos[arm], hands.x[arm], hands.y[arm], hands.z[arm]};
      for (int i = 0; i < 4; ++i) {
        dst[i][0] = src[i].x;
        dst[i][1] = src[i].y;
        dst[i][2] = src[i].z;
      }
    }
    if (car.wheel_ok) wheel = WheelToWorld(anchor, car.wheel);
  }
  const uint32_t globals = Load32(base + skeleton + 20);
  if (!globals) return;
  const IkSettings cfg = ReadIkSettings();
  // Free hands use the grip-1 hand convention (the rim pose is built in it; vr_grip 0 is the debug option).
  const int grip_mode = car_path ? 1 : cfg.grip;
  if (g_hinge_skeleton != skeleton) {
    g_hinge_skeleton = skeleton;
    g_hinge_valid[0] = g_hinge_valid[1] = false;
  }
  // vr_ik_pole 1: the body's right = the shoulder line (right upper arm - left upper arm), level; the view right.
  V3 body_right = FromArray(hands.body_right);
  if (cfg.pole == 1) {
    const int32_t lu = g_ik_index[kIkArm0 + 1].load(std::memory_order_relaxed);
    const int32_t ru = g_ik_index[kIkArm0 + 6 + 1].load(std::memory_order_relaxed);
    if (lu >= 0 && ru >= 0) {
      V3 line = BonePos(base, globals, ru) - BonePos(base, globals, lu);
      line.z = 0.0f;
      if (Length(line) > 0.1f) body_right = Normalize(line);
    }
  }
  // both clip hands (still animated: no arm is solved yet) measured first: on the wheel or not (ClipGate), and
  // their clock angle (the visible wheel's turn for RimFollow).
  struct ClipArm {
    bool ok = false, on_wheel = true, cw_ok = false;
    V3 wrist{};
    gta4_vr_body::HandFrame hf;
    float cw = 0.0f;
  };
  ClipArm clip[2];
  if (car_path) {
    for (int arm = 0; arm < 2; ++arm) {
      const int32_t hb = g_ik_index[kIkArm0 + 6 * arm + 3].load(std::memory_order_relaxed);
      int32_t fi[4];
      bool ok = hb >= 0;
      const int fidx[4] = {0, 3, 6, 12};
      for (int i = 0; i < 4; ++i) {
        fi[i] = g_ik_index[kIkFingers0 + 17 * arm + fidx[i]].load(std::memory_order_relaxed);
        ok = ok && fi[i] >= 0;
      }
      ClipArm& c = clip[arm];
      if (!ok) continue;
      c.ok = true;
      c.wrist = BonePos(base, globals, hb);
      c.hf = gta4_vr_body::MeasureHand(c.wrist, BonePos(base, globals, fi[0]), BonePos(base, globals, fi[1]),
                                       BonePos(base, globals, fi[2]), BonePos(base, globals, fi[3]), arm == 1);
      const V3 point = gta4_vr_drive::ClipPoint(c.wrist, c.hf.knuckle, car.rim.fit_point, car.rim.knuckle_len);
      c.on_wheel = car.clip_gate == 0 || g_clip[arm].Update(car.wheel_ok, wheel, point);
      if (car.wheel_ok && c.on_wheel) {
        const V3 d = point - wheel.c;
        const V3 pl = d - wheel.axis * Dot(d, wheel.axis);
        c.cw_ok = Length(pl) > 0.02f;
        if (c.cw_ok) c.cw = gta4_vr_drive::CwAngle(wheel, pl);
      }
      g_car_clip[arm].store(c.on_wheel ? 1 : 0, std::memory_order_relaxed);
      // Counted only when the arm is actually handed to the clip (a held arm is exempt with clip_gate 1).
      if (car_hands && !gta4_vr_drive::ClipGateKeeps(car.clip_gate, c.on_wheel, car.held[arm]))
        g_car_clipoff[arm].fetch_add(1, std::memory_order_relaxed);
    }
  }
  const bool clip_cw_ok[2] = {clip[0].cw_ok, clip[1].cw_ok};
  const float clip_cw[2] = {clip[0].cw, clip[1].cw};
  for (int arm = 0; arm < 2; ++arm) {
    if (!car_path && !hands.valid[arm]) continue;
    int32_t bone[6];
    bool ok = true;
    for (int i = 0; i < 6; ++i) {
      bone[i] = g_ik_index[kIkArm0 + 6 * arm + i].load(std::memory_order_relaxed);
      ok = ok && bone[i] >= 0;
    }
    int32_t finger[kIkFingerCount];
    for (int i = 0; i < kIkFingerCount; ++i) {
      finger[i] = g_ik_index[kIkFingers0 + 17 * arm + i].load(std::memory_order_relaxed);
      ok = ok && finger[i] >= 0;
    }
    if (!ok) continue;
    const bool right_arm = arm == 1;
    const float side = right_arm ? 1.0f : -1.0f;
    const int32_t upper = bone[1], fore = bone[2], hand = bone[3], upper_roll = bone[4],
                  fore_roll = bone[5];
    const V3 s = BonePos(base, globals, upper), e0 = BonePos(base, globals, fore),
             h0 = BonePos(base, globals, hand);
    const float a = Length(e0 - s), b = Length(h0 - e0);
    if (a < 0.05f || b < 0.05f) continue;
    V3 cx = FromArray(hands.x[arm]);
    gta4_vr_body::GripHand g;
    float open = 0.0f;
    float w_arm = 1.0f;  // 0 the clip's arm, 1 the IK arm (always 1 off the car path: on foot exactly)
    if (car_path) {
      // Wanted: free hands published this update, the controller tracked, the clip's hand on the wheel or (clip_gate 1)
      // this hand holds the rim.
      const bool keeps = gta4_vr_drive::ClipGateKeeps(car.clip_gate, clip[arm].on_wheel, car.held[arm]);
      const bool want = car_hands && hands.valid[arm] && keeps;
      // A deliberate hand-over to the clip (not seated / drive-by / the clip's hand left the wheel) fades at once; a
      // dropout (stale publish, tracking, first person) first holds the last pose for arm_grace_s.
      const bool to_clip = handover || !keeps;
      w_arm = g_arm_w[arm].Step(want, car_dt, car.arm_ramp_s, to_clip ? 0.0f : car.arm_grace_s);
      g_car_w[arm].store(w_arm, std::memory_order_relaxed);
      if (w_arm <= 0.0f) continue;  // the clip's arm, untouched
      if (want) {
        const V3 cy = FromArray(hands.y[arm]), cz = FromArray(hands.z[arm]);
        g = gta4_vr_body::GripToHand(grip_mode, FromArray(hands.pos[arm]), cx, cy, cz, right_arm);
        // A hand holding the rim: blended (HandBlend, vr_drive_hand_ramp_ms) from the controller onto the rim pose.
        // socket (rim_socket 0): held = on the rim (no own-angle needed: GT2 draws it at the socket at once).
        const bool socket = car.rim_socket == gta4_vr_drive::kSocketShared;
        const bool on_rim = car.wheel_ok && car.held[arm] && (socket || car.rim_ok[arm]);
        if (car.rim_ok[arm]) g_rim_last_cw[arm] = car.rim_cw[arm];  // the player's own clock angle (sockdev)
        if (socket) {
          // GT2 vr_driving_visuals.cpp:69-72 / :132-134: 9 / 3 o'clock turned by the wheel angle, both hands.
          g_follow[arm] = gta4_vr_drive::RimFollow{};
          if (on_rim)
            g_rim_draw_cw[arm] = gta4_vr_drive::HeldHandCw(car.rim_socket, arm, car.theta_cw, g_rim_last_cw[arm]);
        } else if (car.rim_follow != 0) {
          // the drawn grab angle follows the clip hands' turn since the grab.
          const bool follow_held = car.wheel_ok && car.held[arm] && (on_rim || g_follow[arm].on);
          const float cw_draw = g_follow[arm].Step(follow_held, g_rim_last_cw[arm], clip_cw_ok, clip_cw, true);
          if (g_follow[arm].on) {
            g_rim_draw_cw[arm] = cw_draw;
            const float div = std::fabs(g_follow[arm].div) / gta4_vr_drive::kDeg;
            if (div > g_car_div[arm].load(std::memory_order_relaxed)) g_car_div[arm].store(div, std::memory_order_relaxed);
          }
        } else {
          // First commit (A/B): the hand's own clock angle ref + theta; RimFollow not called.
          g_follow[arm] = gta4_vr_drive::RimFollow{};
          if (car.wheel_ok && car.held[arm])
            g_rim_draw_cw[arm] = gta4_vr_drive::HeldHandCw(car.rim_socket, arm, car.theta_cw, g_rim_last_cw[arm]);
        }
        if (on_rim) {
          g_car_sock[arm].store(g_rim_draw_cw[arm] / gta4_vr_drive::kDeg, std::memory_order_relaxed);
          if (car.rim_ok[arm])
            StoreMaxAbs(g_car_sockdev[arm],
                        gta4_vr_drive::WrapPi(g_rim_draw_cw[arm] - car.rim_cw[arm]) / gta4_vr_drive::kDeg);
        }
        const float w_rim = g_rim_blend[arm].Step(on_rim, car_dt, car.ramp_s);
        int mode = 1;
        if (w_rim > 0.0f && car.wheel_ok) {
          const float cw = g_rim_draw_cw[arm];
          gta4_vr_body::GripHand rim;
          bool done = false;
          if (car.rim_pose == gta4_vr_drive::kRimNeutral) {
            // A/B (our adaptation): the model's cached NEUTRAL clip hand turned onto the angle (vehicle frame).
            gta4_vr_body::GripHand loc;
            done = gta4_vr_drive::RimHandNeutral(car.wheel, car.neutral, arm, cw, car.rim, &loc);
            if (done) {
              rim = {FromLocal(anchor, loc.wrist), Normalize(FromLocalDir(anchor, loc.knuckle), loc.knuckle),
                     Normalize(FromLocalDir(anchor, loc.second), loc.second)};
              mode = 6;
            }
          }
          if (!done && (car.rim_pose == gta4_vr_drive::kRimSocket || car.rim_pose == gta4_vr_drive::kRimNeutral)) {
            // default: the literal SA / GT2 anatomical socket frame.
            rim = gta4_vr_drive::RimSocketHand(wheel, cw, right_arm, car.rim, car.rim_roll);
            mode = 5;
            done = true;
          }
          if (!done && car.rim_pose == gta4_vr_drive::kRimAnim) {
            // The clip's own hand (measured above, before any arm was solved) turned onto the grab angle.
            done = clip[arm].ok && clip[arm].hf.ok &&
                   gta4_vr_drive::RimHandFromAnim(wheel, h0, clip[arm].hf.knuckle, clip[arm].hf.palm, cw, car.rim, &rim);
            mode = 2;
          }
          if (!done) {
            const bool design = car.rim_pose == gta4_vr_drive::kRimDesign;
            rim = design ? gta4_vr_drive::RimHandDesign(wheel, cw, right_arm, car.rim)
                         : gta4_vr_drive::RimHandSynth(wheel, cw, right_arm, car.rim);
            mode = design ? 4 : 3;
          }
          g = gta4_vr_drive::BlendHand(g, rim, w_rim);
        }
        open = gta4_vr_drive::HandOpen(car.open, car.grip[arm], w_rim);
        // The pose to hold / fade from (vehicle frame: it moves with the car).
        g_last_local[arm] = {ToLocalPos(anchor, g.wrist), ToLocalDir(anchor, g.knuckle), ToLocalDir(anchor, g.second)};
        g_last_cx_local[arm] = ToLocalDir(anchor, cx);
        g_last_open[arm] = open;
        g_last_mode[arm] = mode;
        g_last_ok[arm] = true;
      } else {
        if (!g_last_ok[arm]) continue;
        g = {FromLocal(anchor, g_last_local[arm].wrist), FromLocalDir(anchor, g_last_local[arm].knuckle),
             FromLocalDir(anchor, g_last_local[arm].second)};
        cx = FromLocalDir(anchor, g_last_cx_local[arm]);
        open = g_last_open[arm];
        g_car_hold.fetch_add(1, std::memory_order_relaxed);
      }
      if (ArmRdrCar(base, skeleton, arm, g, w_arm, open)) continue;  // (vr_arm_rdr_car; OFF / refused: false)
      if (w_arm < 1.0f) {
        // Part way between the clip's hand (wrist, knuckles, palm) and the IK hand; the pole below likewise.
        if (!clip[arm].ok || !clip[arm].hf.ok) {
          if (w_arm < 0.5f) continue;
        } else {
          const gta4_vr_body::GripHand anim{h0, clip[arm].hf.knuckle, clip[arm].hf.palm};
          g = gta4_vr_drive::BlendHand(anim, g, w_arm);
        }
      }
      open *= w_arm;
      g_car_mode[arm].store(g_last_mode[arm], std::memory_order_relaxed);
      g_car_open[arm].store(open, std::memory_order_relaxed);
    } else {
      const V3 cy = FromArray(hands.y[arm]), cz = FromArray(hands.z[arm]);
      g = gta4_vr_body::GripToHand(grip_mode, FromArray(hands.pos[arm]), cx, cy, cz, right_arm);
    }
    V3 target = g.wrist;
    const float want = Length(target - s);
    const V3 dir = Normalize(target - s, Normalize(h0 - s));
    const float dist = std::clamp(want, std::fabs(a - b) + 0.01f, (a + b) * 0.999f);
    target = s + dir * dist;
    g_ik_stat[arm][0].store(want * 100.0f, std::memory_order_relaxed);
    g_ik_stat[arm][1].store((a + b) * 100.0f, std::memory_order_relaxed);
    g_ik_stat[arm][2].store(std::max(0.0f, want - dist) * 100.0f, std::memory_order_relaxed);
    // Elbow pole (gta4_vr_body::ArmPole); the back of the hand = grip +X (right) / -X (left). in the car (RDR1
    // VrArmIk.h :491, vr_drive_pole_target 1): the back of the DRAWN hand (-g.second; the socket's on the rim).
    // the car path's own solver / roll switches (vr_drive_ik_solver 1 / vr_drive_ik_roll 50); on foot vr_ik_*.
    const int ik_solver = car_path ? car.ik_solver : cfg.solver;
    const float ik_roll = car_path ? car.ik_roll : cfg.roll;
    const V3 hand_back = car_path ? gta4_vr_drive::CarHandBack(car.pole_target, g.second, cx, side) : cx * side;
    const V3 anim_pole = Normalize((e0 - s) - dir * Dot(e0 - s, dir), {0, 0, -1});
    V3 pole = gta4_vr_body::ArmPole(cfg.pole, dir, body_right, side, hand_back, anim_pole);
    // part way back to the clip's own elbow (weight 0 = the animated arm exactly).
    if (w_arm < 1.0f) pole = gta4_vr_drive::ArmPoleBlend(anim_pole, pole, dir, w_arm);
    const V3 elbow = gta4_vr_drive::ElbowPoint(s, dir, a, b, dist, pole);
    // Upper arm: swing towards the new elbow (the whole chain follows). vr_ik_solver 1: hinge frame (the animated
    // elbow hinge onto the solved one) / no hinge: the minimal rotation.
    M3 r1 = RotationBetween(e0 - s, elbow - s);
    if (ik_solver == 1) {
      const V3 rows[3] = {BoneRow(base, globals, upper, 0), BoneRow(base, globals, upper, 1),
                          BoneRow(base, globals, upper, 2)};
      V3 remembered{};
      const float* hl = g_hinge_local[arm];
      if (g_hinge_valid[arm]) remembered = rows[0] * hl[0] + rows[1] * hl[1] + rows[2] * hl[2];
      M3 swing;
      V3 n0;
      if (gta4_vr_body::HingeSwing(e0 - s, h0 - e0, elbow - s, pole, dir, g_hinge_valid[arm] ? &remembered : nullptr,
                                   &swing, &n0)) {
        r1 = swing;
        if (Length(Cross(Normalize(e0 - s), Normalize(h0 - e0))) >= 0.1f) {  // a measured hinge: remember it
          const V3 local = Normalize(V3{Dot(n0, rows[0]), Dot(n0, rows[1]), Dot(n0, rows[2])}, {0, 0, 0});
          if (Length(local) > 0.5f) {
            g_hinge_local[arm][0] = local.x;
            g_hinge_local[arm][1] = local.y;
            g_hinge_local[arm][2] = local.z;
            g_hinge_valid[arm] = true;
          }
        }
      }
    }
    for (int32_t i : {upper, upper_roll, fore, fore_roll, hand}) RotateBone(base, globals, i, r1, s);
    for (int32_t i : finger) RotateBone(base, globals, i, r1, s);
    // Forearm: swing the wrist onto the target.
    const V3 h1 = BonePos(base, globals, hand);
    const M3 r2 = RotationBetween(h1 - elbow, target - elbow);
    for (int32_t i : {fore, fore_roll, hand}) RotateBone(base, globals, i, r2, elbow);
    for (int32_t i : finger) RotateBone(base, globals, i, r2, elbow);
    // Hand: the animated hand frame onto the controller's.
    //  grip 1: knuckles = wrist -> middle finger base, palm from the index / little finger bases (fingers 3, 6, 12:
    //    thumb 0-2, then index, middle, ring, little 3 bones each) onto GripToHand's knuckles / palm.
    //  grip 0: knuckles from all 12 non-thumb finger bones (moved with the finger curl), thumb side from the thumb
    //    base, onto the controller's -z / +y.
    const V3 hp = BonePos(base, globals, hand);
    M3 r3;
    if (grip_mode == 1) {
      const gta4_vr_body::HandFrame hf = gta4_vr_body::MeasureHand(
          hp, BonePos(base, globals, finger[0]), BonePos(base, globals, finger[3]),
          BonePos(base, globals, finger[6]), BonePos(base, globals, finger[12]), right_arm);
      if (hf.ok) r3 = gta4_vr_body::HandAlign(hf.knuckle, hf.palm, g.knuckle, g.second);
    } else {
      V3 knuckles{};
      for (int i = 3; i < kIkFingerCount; ++i) knuckles = knuckles + BonePos(base, globals, finger[i]);
      knuckles = knuckles * (1.0f / float(kIkFingerCount - 3));
      r3 = gta4_vr_body::HandAlign(knuckles - hp, BonePos(base, globals, finger[0]) - hp, g.knuckle, g.second);
    }
    RotateBone(base, globals, hand, r3, hp);
    for (int32_t i : finger) RotateBone(base, globals, i, r3, hp);
    // vr_ik_roll: a share of the hand's twist about the forearm into the forearm roll bone (RDR1 rollShare 0.5: no
    // candy-wrapper wrist when the controller rolls). in the car vr_drive_ik_roll (default 50); the twist is logged
    // (GTA4Wheel twist=).
    {
      const V3 axis = Normalize(hp - BonePos(base, globals, fore), dir);
      const float twist = std::clamp(gta4_vr_body::TwistAbout(r3, axis), -2.6f, 2.6f);
      if (car_path) StoreMaxAbs(g_car_twist[arm], twist / gta4_vr_drive::kDeg);
      if (ik_roll > 0.0f && std::fabs(twist) > 1e-4f)
        RotateBone(base, globals, fore_roll, gta4_vr_body::AxisAngleM(axis, twist * ik_roll),
                   BonePos(base, globals, fore_roll));
    }
    // A free hand in the car opens from the clip's fist (closing with the grip; closed on the rim).
    if (open > 0.01f) OpenHand(base, globals, finger, BonePos(base, globals, hand), open);
    g_ik_applied.fetch_add(1, std::memory_order_relaxed);
  }
}

// ---- hidden head (first person) --------------------------------------------------
// The neck subtree (neck, head, face bones, head attachments: the bone indices
// from the neck up to the left clavicle, depth-first order) collapses onto the
// neck joint (scale 1e-3 about it), as RDR1 VR does in its skinning: the head
// mesh, hair and a hat vanish into the neck. Arms (IK) are unaffected. The
// shadow loses the head too (the same matrices skin every pass).
// the head bone in the anchor's frame (see g_head_local).
// LOCO-BACKWARD (vr_head_frame 1, OUR adaptation): on foot with the visible body yaw on, in WORLD axes about the ped
// position (gta4_vr_body_logic.h HeadToLocal): the capsule turns up to 48 deg between this update and the camera, the
// visible head (body yaw) does not. Runs AFTER ApplyBodyYaw, so the eye sits at the visible neck.
bool HeadLockKeepsHeadLocal(uint8_t* base, uint32_t skeleton);  // gta4_vr_head_lock.inc (head lock ON only)
void StoreHeadLocal(uint8_t* base, uint32_t skeleton) {
  using namespace gta4_quest_vr;
  // IK2 fix B1: head lock on, *(skeleton+20) not rebuilt by this call (r5 mismatch) and still shifted: keep the
  // previous (unshifted) head point. Lock off: false after one atomic load (the classic path).
  if (HeadLockKeepsHeadLocal(base, skeleton)) return;
  const uint32_t globals = Load32(base + skeleton + 20);
  const int32_t head = g_ik_index[kIkHead].load(std::memory_order_relaxed);
  Anchor anchor;
  if (!globals || head < 0 ||
      !PlayerAnchor(base, PedPointer(base, g_player_ped.load(std::memory_order_relaxed)), &anchor)) {
    g_head_local_valid.store(false, std::memory_order_relaxed);
    return;
  }
  const V3 h = BonePos(base, globals, head);
  const gta4_vr_body::BodyYawConfig body = gta4_vr_loco::BodyYawSettings();
  const bool world = !anchor.vehicle && body.yaw && body.head_frame;
  V3 lv = gta4_vr_body::HeadToLocal(h - V3{anchor.p[0], anchor.p[1], anchor.p[2]}, FromArray(anchor.r),
                                    FromArray(anchor.f), FromArray(anchor.u), world);
  // (plan risk 11, vr_head_frame 2, A/B; default 1 keeps the full offset): only the head height.
  if (world && body.head_vertical_only) lv = gta4_vr_body::HeadToLocalVerticalOnly(lv);
  const float l[3] = {lv.x, lv.y, lv.z};
  if (!(std::fabs(l[0]) < 5.0f && std::fabs(l[1]) < 5.0f && std::fabs(l[2]) < 5.0f)) {
    g_head_local_valid.store(false, std::memory_order_relaxed);
    return;
  }
  for (int i = 0; i < 3; ++i) g_head_local[i].store(l[i], std::memory_order_relaxed);
  g_head_local_anchor.store(anchor.entity, std::memory_order_relaxed);
  g_head_local_world.store(world, std::memory_order_relaxed);
  g_head_local_valid.store(true, std::memory_order_relaxed);
}

// ---- LOCO-BACKWARD: the visible body yaw ------------------------------------
// Port of RDR1 VrBody.h hook A's body yaw (gta4_vr_body_logic.h BodyYawUpdate / ApplyYawAngle): the whole skeleton
// (every bone global) turns about Z through the ped position so that the clavicle line faces the smoothed head forward
// (tau 80 ms, max 180 deg, 0.2 s weight ramp, look-down freeze -50 / -42 deg held 0.3 s, breakaway 40 deg, re-engage
// 0.35 s). The capsule (H1 / the heading) is unchanged: walking back, the body faces the head ("moonwalk", as in RDR1).
// Runs right after the skeleton update and BEFORE StoreHeadLocal (the eye at the visible neck), the arm IK (from the
// rotated globals) and HideHead. Bone count: crSkeletonData (*(skeleton+4)) +20 u16, as sub_828D5060 reads it
// (gta4_recomp.71.cpp:31409-31413). The gate and the head forward come from the camera hook (gta4_vr_loco PublishHead).
// GTA IV rebuilds every global from the locals in sub_828D5060, so nothing is baked (RDR1 writes L0; here sticky =
// false). step 7W: the yaw state lives at file scope (was this function's static; same object, same thread) so the head
// lock (gta4_vr_head_lock.inc) reads this update's freeze / smoothed forward / breakaway; g_yaw_ran = BodyYawUpdate
// ran.
gta4_vr_body::BodyYawState g_yaw_state;  // skeleton hook of the player only (the thread of the arm IK statics)
gta4_vr_body::BodyYawStep g_yaw_step;
bool g_yaw_ran = false;
void HeadLockYawSnap(gta4_vr_body::BodyYawState& st);  // gta4_vr_head_lock.inc (head lock ON only)
void ApplyBodyYaw(uint8_t* base, uint32_t skeleton) {
  using namespace gta4_quest_vr;
  gta4_vr_body::BodyYawState& st = g_yaw_state;
  g_yaw_ran = false;
  // Step 7W: RDR1's warp snap (the lean re-latch) before the yaw block, only with the head lock on.
  if (gta4_vr_headlock_link::g_on.load(std::memory_order_relaxed)) HeadLockYawSnap(st);
  static bool logged_count = false;
  const gta4_vr_body::BodyYawConfig cfg = gta4_vr_loco::BodyYawSettings();
  const gta4_vr_loco::HeadSample hs = gta4_vr_loco::ReadHead();
  const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count();
  const int64_t age_ns = hs.ns > 0 && now_ns >= hs.ns ? now_ns - hs.ns : INT64_MAX;
  uint32_t flags = 0;
  float vis_yaw = NAN;
  uint32_t bones = 0;
  if (!cfg.yaw && st.yaw_weight <= 0.0f) {  // vr_body_yaw 0 and ramped out: nothing (the earlier skeleton)
    st = {};
  } else {
    gta4_vr_body::BodyYawFrame f;
    // The camera publishes every frame; one frame's head serves every skeleton update until the next (RDR1: the
    // frame's plan). The gate is that frame's; a sample older than holdS (0.5 s) is no head and no open gate.
    f.gate_open = hs.gate == 0 && age_ns < int64_t(double(cfg.hold_s) * 1e9);
    f.head_now = hs.valid && age_ns < 100000000;
    f.head_fwd = FromArray(hs.fwd);
    f.up = {0.0f, 0.0f, 1.0f};
    f.now_ns = uint64_t(now_ns);
    const gta4_vr_body::BodyYawStep step = gta4_vr_body::BodyYawUpdate(st, f, cfg);
    g_yaw_step = step;  // Step 7W (read by the head lock only)
    g_yaw_ran = true;
    flags = (st.frozen ? 1u : 0u) | (st.breakaway ? 2u : 0u) | (st.pitch_latched ? 4u : 0u) |
            (f.gate_open ? 8u : 0u) | (step.head_recent ? 16u : 0u);
    const uint32_t globals = Load32(base + skeleton + 20);
    const uint32_t data = Load32(base + skeleton + 4);
    const int32_t clav_l = g_ik_index[kIkArm0].load(std::memory_order_relaxed);      // bone 1216
    const int32_t clav_r = g_ik_index[kIkArm0 + 6].load(std::memory_order_relaxed);  // bone 1223
    uint32_t count = 0;
    if (data && data < 0xF0000000u) {
      uint16_t raw;
      std::memcpy(&raw, base + data + 20, 2);
      raw = __builtin_bswap16(raw);
      if (!logged_count) {
        logged_count = true;
        __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "body yaw: player skeleton %08X bone count %u (clamped 1..256)",
                            skeleton, unsigned(raw));
      }
      count = raw >= 1 ? std::min<uint32_t>(raw, 256u) : 0u;
    }
    Anchor anchor;
    const bool anchored = PlayerAnchor(base, PedPointer(base, g_player_ped.load(std::memory_order_relaxed)), &anchor);
    if (globals && count && clav_l >= 0 && clav_r >= 0 && uint32_t(clav_l) < count && uint32_t(clav_r) < count &&
        anchored && !anchor.vehicle) {
      const gta4_vr_body::BodyBasis basis =
          gta4_vr_body::BodyBasisFromClavicles(BonePos(base, globals, clav_r), BonePos(base, globals, clav_l), f.up);
      float delta = 0.0f;
      if (step.apply) {
        delta = gta4_vr_body::ApplyYawAngle(basis, st.smooth_fwd, st.yaw_weight,
                                            cfg.yaw_max_deg * gta4_vr_body::yaw::kDegToRad, false, st.acc);
      }
      V3 fwd = basis.forward;
      if (delta != 0.0f) {
        const M3 r = gta4_vr_body::AxisAngleM(basis.up, delta);
        const V3 pivot{anchor.p[0], anchor.p[1], anchor.p[2]};
        for (uint32_t i = 0; i < count; ++i) RotateBone(base, globals, int32_t(i), r, pivot);
        fwd = r * fwd;
        bones = count;
        flags |= 32u;
      }
      if (basis.valid) vis_yaw = std::atan2(fwd.y, fwd.x);
    }
  }
  g_body_yaw_deg.store(st.acc / gta4_vr_body::yaw::kDegToRad, std::memory_order_relaxed);
  g_body_yaw_weight.store(st.yaw_weight, std::memory_order_relaxed);
  g_body_vis_yaw.store(vis_yaw, std::memory_order_relaxed);
  g_body_yaw_flags.store(flags, std::memory_order_relaxed);
  g_body_yaw_bones.store(bones, std::memory_order_relaxed);
  g_body_yaw_gate.store(hs.gate, std::memory_order_relaxed);
}

#include "gta4_vr_head_lock.inc"  // Step 7W: ArmRdrHeadLock, HeadLockYawSnap, the GTA4Arm "lock" group

// ---- HEAD-HIDE: the hidden head ---------------------------------------------------
// The published range of the collapsed world matrices: guest addresses [lo, hi) packed into ONE 64-bit word
// (gta4_vr_body_logic.h head::PackCollapseRange; 0 = none). race fix: the earlier code stored hi = 0 at the start of
// HideHead and lo / hi at its end, so an eye write (sub_82225208) on another thread in between was not rescaled;
// head::PublishCollapse keeps the previous range published while the bones are collapsed and replaces it in one store.
std::atomic<uint64_t> g_collapse_range{0};
std::atomic<uint32_t> g_eye_rescales{0};
// H0 fail-closed count: skeleton updates where HIDE HEAD was on in first person but HideHead had no valid range (why
// bits: 1 no world matrices, 2 neck / head / clavicle index unknown or out of order, 4 [neck, clavicle) wider than 48
// bones). The head then stays drawn; nothing else is hidden yet (the render-side decision is a follow-up).
std::atomic<uint32_t> g_hide_ok{0}, g_hide_fail{0}, g_hide_fail_why{0};

gta4_vr_body::head::Mat34 LoadMat(const uint8_t* m) {
  return {{LoadF(m), LoadF(m + 4), LoadF(m + 8)},
          {LoadF(m + 16), LoadF(m + 20), LoadF(m + 24)},
          {LoadF(m + 32), LoadF(m + 36), LoadF(m + 40)},
          {LoadF(m + 48), LoadF(m + 52), LoadF(m + 56)}};
}

int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void HideHead(uint8_t* base, uint32_t skeleton) {
  using namespace gta4_quest_vr;
  // The matrix-set path's bookkeeping (effective path, 5 s line); the skeleton collapse below runs on both paths
  // (MATRIX SET collapses the set on top of it), never in the external view (gta4_vr_view_mode.h); view 0 = the
  // condition, same short-circuit order.
  Gta4VrHeadHideNotePlayerUpdate(base, skeleton);
  // VR-HUD3: CUTSCENES FIRST PERSON on the player (camera hook, xr_cutscene_logic.h g_fp_player) collapses the head too
  // (RDR1 FIRST PERSON hides John's head).
  if (!(g_first_person.load(std::memory_order_relaxed) || quest_cutscene::g_fp_player.load(std::memory_order_relaxed)) ||
      !gta4_vr_head_hide::OldPathCollapses(quest_xr::menu::Setting("hide_head", 1) != 0, true,
                                           gta4_vr::HeadDrawn())) {
    g_head_collapsed.store(false, std::memory_order_relaxed);
    gta4_vr_body::head::PublishCollapse(g_collapse_range, false, 0, 0, [] {});
    return;
  }
  const uint32_t globals = Load32(base + skeleton + 20);
  const int32_t neck = g_ik_index[kIkNeck].load(std::memory_order_relaxed);
  const int32_t head = g_ik_index[kIkHead].load(std::memory_order_relaxed);
  const int32_t clavicle = g_ik_index[kIkArm0].load(std::memory_order_relaxed);
  uint32_t why = 0;
  if (!globals) why |= 1u;
  if (neck < 0 || head <= neck || clavicle <= head) {
    why |= 2u;
  } else if (clavicle - neck > 48) {
    why |= 4u;
  }
  if (why) {  // fail closed: count and log (every 5 s while it lasts); the head is drawn
    g_head_collapsed.store(false, std::memory_order_relaxed);
    gta4_vr_body::head::PublishCollapse(g_collapse_range, false, 0, 0, [] {});
    const uint32_t n = g_hide_fail.fetch_add(1, std::memory_order_relaxed) + 1;
    g_hide_fail_why.fetch_or(why, std::memory_order_relaxed);
    static int64_t next_log = 0;  // skeleton hook of the player only
    const int64_t now = SteadyMs();
    if (now >= next_log) {
      next_log = now + 5000;
      __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                          "hide head: NO valid range (why 0x%x: 1 globals, 2 indices, 4 span) neck %d head %d clavicle "
                          "%d globals %08X | %u failed updates so far: the head is drawn",
                          why, neck, head, clavicle, globals, n);
    }
    return;
  }
  const V3 pivot = BonePos(base, globals, neck);
  const V3 head_pos = BonePos(base, globals, head);
  g_head_world[0].store(head_pos.x, std::memory_order_relaxed);
  g_head_world[1].store(head_pos.y, std::memory_order_relaxed);
  g_head_world[2].store(head_pos.z, std::memory_order_relaxed);
  constexpr float kEps = 1e-3f;
  Gta4VrHeadShadowBefore(base, skeleton, globals, neck, clavicle);  // C3 HEAD SHADOW (off: one relaxed load)
  gta4_vr_body::head::PublishCollapse(
      g_collapse_range, true, globals + uint32_t(neck) * 64, globals + uint32_t(clavicle) * 64, [&] {
        for (int32_t i = neck; i < clavicle; ++i) {
          uint8_t* m = base + globals + uint32_t(i) * 64;
          const V3 p = BonePos(base, globals, i);
          if (Length(p - pivot) > 0.4f) continue;  // not a head bone after all
          for (int k = 0; k < 12; ++k) {
            if ((k & 3) == 3) continue;  // rows are float4: keep w
            StoreF(m + (k / 4) * 16 + (k & 3) * 4, LoadF(m + (k / 4) * 16 + (k & 3) * 4) * kEps);
          }
          const V3 q = pivot + (p - pivot) * kEps;
          StoreF(m + 48, q.x);
          StoreF(m + 52, q.y);
          StoreF(m + 56, q.z);
        }
      });
  Gta4VrHeadShadowAfter(base);  // C3 HEAD SHADOW: the collapsed bytes (only after a Before that saved)
  g_head_collapsed.store(true, std::memory_order_relaxed);
  g_hide_ok.fetch_add(1, std::memory_order_relaxed);
}

// ---- write / read watch (RE aid; debug.gta4.ik_test 20 / 21 / 22 / 23) ------------------------------------------------
// Up to two pages are protected at a time (g_watch_armed). The first access that faults on an armed page is recorded
// (pc, lr, thread, address, the test mode, the target bone) and that page is unprotected. A fault on a page this code
// ever protected (g_watch_known, a ring that is never cleared) is always ours: the page is made writable again and the
// access retried, also when a pause / resume of the camera hook raced the handler. Arm / disarm / pause / resume
// serialize on g_watch_lock (never taken by the handler).
constexpr uintptr_t kPage = 4096;
constexpr int kWatchRecords = 256;
constexpr int kWatchKnown = 16;
constexpr int kW24Frames = 6;  // ik_test 24: the frame-record walk depth
struct WatchRecord {
  std::atomic<bool> ready{false};
  uintptr_t pc = 0, lr = 0, addr = 0, globals = 0;
  int tid = 0, mode = 0, target = -1;
  // ik_test 24 only: the last bracket boundary passed, the faulting thread's innermost hook B bracket, the update, the aim
  // state, the weapon, and the x29 frame records (return addresses) inside the thread's stack.
  int seg = -1, site = -1, t6 = -1, weapon = -1, nframes = 0;
  uint32_t upd = 0;
  uintptr_t frames[kW24Frames] = {};
};
WatchRecord g_watch_rec[kWatchRecords];
std::atomic<int> g_watch_count{0};
std::atomic<uintptr_t> g_watch_armed[2];
std::atomic<uintptr_t> g_watch_known[kWatchKnown];
std::atomic<uint32_t> g_watch_known_next{0};
std::atomic<int> g_watch_mode{0}, g_watch_target{-1};
std::atomic<uintptr_t> g_watch_globals{0};  // host address of the watched skeleton's world matrices (bone of a hit)
std::atomic_flag g_watch_lock = ATOMIC_FLAG_INIT;
// ik_test 23 counters: frames armed, frames still unread at the next skeleton update (disarmed there).
std::atomic<uint32_t> g_read_armed{0}, g_read_unread{0};
struct sigaction g_previous{};
bool g_handler_installed = false;
// ik_test 24 (IK4 hook B, needs vr_arm_hookb 1): the write watch over the right-arm chain's world matrices, open from
// the end of hook A (our write) to the player's weapon placement (site W) or the next hook A entry; re-armed at every
// hook B bracket boundary while open. Counters per (weapon, aim state); weapon >= 63 -> 63.
// The watch is armed only while NO hook B bracket is open (disarmed at every bracket entry, re-armed when the last one
// closes): the brackets' own writes (L, P, R every frame) are the census' business and no longer spend the records; a
// hit that still lands inside a bracket (another thread's, a race) is counted apart ("in") and not toward the cap; a
// gap counts as closed unhit (end W / end A) only when no page was hit since the last arm.
constexpr int kW24Weapons = 64, kW24Cap = 40;  // records outside a bracket per (weapon, aim state)
std::atomic<bool> g_w24_open{false};
std::atomic<int> g_w24_seg{-1};                 // the last boundary: site * 2 (entry) / site * 2 + 1 (exit)
std::atomic<int> g_w24_inside{0};               // hook B brackets open now (any thread)
std::atomic<bool> g_w24_hit{false};             // a page was hit since the last arm
std::atomic<uintptr_t> g_w24_first{0}, g_w24_last{0}, g_w24_globals{0};
std::atomic<uint32_t> g_w24_gaps[kW24Weapons][2], g_w24_armed[kW24Weapons][2], g_w24_hits[kW24Weapons][2],
    g_w24_hits_in[kW24Weapons][2], g_w24_end_w[kW24Weapons][2], g_w24_end_a[kW24Weapons][2];
int W24Weapon() {
  const int w = gta4_quest_vr::g_player_weapon.load(std::memory_order_relaxed);
  return w >= 0 && w < kW24Weapons - 1 ? w : kW24Weapons - 1;
}
int W24State() {
  return gta4_vr_hookb::StateIndex(gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed));
}

bool KnownPage(uintptr_t page) {
  for (int k = 0; k < kWatchKnown; ++k)
    if (g_watch_known[k].load(std::memory_order_acquire) == page) return true;
  return false;
}

void WatchHandler(int signal, siginfo_t* info, void* context) {
  const uintptr_t address = reinterpret_cast<uintptr_t>(info->si_addr);
  const uintptr_t page = address & ~(kPage - 1);
  for (int k = 0; k < 2; ++k) {
    uintptr_t armed = page;
    if (page && g_watch_armed[k].compare_exchange_strong(armed, 0, std::memory_order_acq_rel)) {
      auto* uc = static_cast<ucontext_t*>(context);
      const int n = g_watch_count.fetch_add(1, std::memory_order_relaxed);
      if (n < kWatchRecords) {
        WatchRecord& r = g_watch_rec[n];
        r.pc = uc->uc_mcontext.pc;
        r.lr = uc->uc_mcontext.regs[30];
        r.addr = address;
        r.globals = g_watch_globals.load(std::memory_order_relaxed);
        r.tid = int(gettid());
        r.mode = g_watch_mode.load(std::memory_order_relaxed);
        r.target = g_watch_target.load(std::memory_order_relaxed);
        if (r.mode == 24) {  // lock-free reads only (signal context)
          r.seg = g_w24_seg.load(std::memory_order_relaxed);
          r.t6 = W24State();
          r.weapon = W24Weapon();
          r.upd = gta4_vr_hookb::g_updates.load(std::memory_order_relaxed);
          uintptr_t lo = 0, hi = 0;
          for (auto& s : g_hb_slot) {
            if (s.tid.load(std::memory_order_acquire) != r.tid) continue;
            r.site = s.site.load(std::memory_order_acquire);
            hi = s.stack_hi.load(std::memory_order_acquire);
            lo = s.stack_lo.load(std::memory_order_relaxed);
            break;
          }
          // AArch64 frame records: [x29] = the caller's x29, [x29 + 8] = the return address. Only inside the thread's
          // own stack (known from its bracket slot), strictly upward.
          uintptr_t fp = uc->uc_mcontext.regs[29];
          r.nframes = 0;
          while (lo && r.nframes < kW24Frames && fp >= lo && fp + 16 <= hi && (fp & 7u) == 0) {
            const uintptr_t* rec = reinterpret_cast<const uintptr_t*>(fp);
            r.frames[r.nframes++] = rec[1];
            if (rec[0] <= fp) break;
            fp = rec[0];
          }
          (r.site < 0 ? g_w24_hits : g_w24_hits_in)[r.weapon][r.t6].fetch_add(1, std::memory_order_relaxed);
          g_w24_hit.store(true, std::memory_order_relaxed);
        }
        r.ready.store(true, std::memory_order_release);
      }
      mprotect(reinterpret_cast<void*>(page), kPage, PROT_READ | PROT_WRITE);
      return;
    }
  }
  if (page && KnownPage(page)) {  // ours, already recorded (or a pause / resume race): retry the access
    mprotect(reinterpret_cast<void*>(page), kPage, PROT_READ | PROT_WRITE);
    return;
  }
  if (g_previous.sa_flags & SA_SIGINFO) {
    g_previous.sa_sigaction(signal, info, context);
  } else if (g_previous.sa_handler == SIG_DFL) {
    ::signal(signal, SIG_DFL);
    raise(signal);
  } else if (g_previous.sa_handler != SIG_IGN) {
    g_previous.sa_handler(signal);
  }
}

struct WatchLock {
  WatchLock() {
    while (g_watch_lock.test_and_set(std::memory_order_acquire)) {
    }
  }
  ~WatchLock() { g_watch_lock.clear(std::memory_order_release); }
};

void InstallWatchHandler() {
  if (g_handler_installed) return;
  struct sigaction action{};
  action.sa_sigaction = WatchHandler;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&action.sa_mask);
  sigaction(SIGSEGV, &action, &g_previous);
  g_handler_installed = true;
}

bool WatchArmed() {
  return g_watch_armed[0].load(std::memory_order_acquire) || g_watch_armed[1].load(std::memory_order_acquire);
}

// Protects the pages of [first, last] (host addresses; at most two pages) with prot (PROT_READ = write watch, PROT_NONE =
// read watch). Nothing when a watch is still armed or `cap` records were taken.
bool ArmWatch(uintptr_t first, uintptr_t last, int prot, int mode, int target, uintptr_t globals, int cap) {
  if (g_watch_count.load(std::memory_order_relaxed) >= cap) return false;
  WatchLock lock;
  InstallWatchHandler();
  if (WatchArmed()) return false;
  const uintptr_t pages[2] = {first & ~(kPage - 1), last & ~(kPage - 1)};
  g_watch_mode.store(mode, std::memory_order_relaxed);
  g_watch_target.store(target, std::memory_order_relaxed);
  g_watch_globals.store(globals, std::memory_order_relaxed);
  for (int k = 0; k < 2; ++k) {
    if (k == 1 && pages[1] == pages[0]) break;
    if (!KnownPage(pages[k])) {
      const uint32_t slot = g_watch_known_next.fetch_add(1, std::memory_order_relaxed) % uint32_t(kWatchKnown);
      g_watch_known[slot].store(pages[k], std::memory_order_release);
    }
    g_watch_armed[k].store(pages[k], std::memory_order_release);
    mprotect(reinterpret_cast<void*>(pages[k]), kPage, prot);
  }
  return true;
}
// Unprotects whatever is still armed; true when something was.
bool DisarmWatch() {
  WatchLock lock;
  bool any = false;
  for (int k = 0; k < 2; ++k) {
    const uintptr_t page = g_watch_armed[k].exchange(0, std::memory_order_acq_rel);
    if (page) {
      mprotect(reinterpret_cast<void*>(page), kPage, PROT_READ | PROT_WRITE);
      any = true;
    }
  }
  return any;
}

// ---- ik_test 24: who writes the right-arm chain in the gap between our write and the weapon placement ----------------
bool W24On() { return gta4_vr_hookb::g_mode.load(std::memory_order_relaxed) == 1 && TestMode() == 24; }
// Arms the watch over [first, last] (the pages of the lowest / highest chain bone: at most two pages; a chain spread over
// more pages has its middle pages unwatched) unless armed or this (weapon, state) has its records.
void W24Arm() {
  const uintptr_t first = g_w24_first.load(std::memory_order_relaxed), last = g_w24_last.load(std::memory_order_relaxed);
  if (!first || !last) return;
  const int w = W24Weapon(), st = W24State();
  if (g_w24_hits[w][st].load(std::memory_order_relaxed) >= uint32_t(kW24Cap)) return;
  if (g_w24_inside.load(std::memory_order_acquire) > 0) return;  // never inside a bracket
  g_w24_hit.store(false, std::memory_order_relaxed);
  if (ArmWatch(first, last, PROT_READ, 24, -1, g_w24_globals.load(std::memory_order_relaxed), kWatchRecords))
    g_w24_armed[w][st].fetch_add(1, std::memory_order_relaxed);
}
// Closes the gap (`at_w`: the weapon placement; else the next hook A entry). Counts a gap still armed with no page hit
// since the last arm (= no write since then; DisarmWatch alone also reports a second page still armed after a hit).
void W24Close(bool at_w) {
  if (!g_w24_open.exchange(false, std::memory_order_acq_rel)) return;
  if (g_watch_mode.load(std::memory_order_relaxed) != 24 || !DisarmWatch()) return;
  if (g_w24_hit.load(std::memory_order_relaxed)) return;
  const int w = W24Weapon(), st = W24State();
  (at_w ? g_w24_end_w : g_w24_end_a)[w][st].fetch_add(1, std::memory_order_relaxed);
}
// hook B bracket entry / exit / sequence point (gta4_vr_arm_hookb.inc): the segment the next hit falls in; a bracket
// entry disarms (no count), the last bracket's exit or a sequence point outside every bracket re-arms.
void HookBWatchBoundary(uint8_t*, uint32_t, int seg, bool point) {
  int inside = g_w24_inside.load(std::memory_order_relaxed);
  if (!point) inside = (seg & 1) ? g_w24_inside.fetch_sub(1, std::memory_order_acq_rel) - 1
                                 : g_w24_inside.fetch_add(1, std::memory_order_acq_rel) + 1;
  if (!g_w24_open.load(std::memory_order_acquire)) return;
  g_w24_seg.store(seg, std::memory_order_relaxed);
  if (!W24On()) return;
  if (!point && !(seg & 1)) {
    if (g_watch_mode.load(std::memory_order_relaxed) == 24) DisarmWatch();
    return;
  }
  if (inside <= 0 && !WatchArmed()) W24Arm();
}
// Site W (the player's weapon placement entry): the gap ends.
void HookBWatchDisarm24() { W24Close(true); }
// The end of hook A (after HookBAfterUpdate): open the gap over the right chain of this update's snapshot.
void HookBWatchOpen(uint8_t* base, uint32_t skeleton) {
  if (!W24On()) return;
  W24Close(false);
  int lo = -1, hi = -1;
  {
    std::lock_guard<std::mutex> lock(g_hb.mu);
    const gta4_vr_hookb::ArmSnap& s = g_hb.snap[1];
    if (!HookBHave(s, skeleton)) return;
    for (int k = 0; k < s.n; ++k) {
      const int b = s.rig.abs[k];
      lo = lo < 0 ? b : std::min(lo, b);
      hi = std::max(hi, b);
    }
  }
  const uint32_t globals = Load32(base + skeleton + 20);
  if (lo < 0 || !globals) return;
  const uintptr_t host = reinterpret_cast<uintptr_t>(base + globals);
  g_w24_first.store(host + uint32_t(lo) * 64, std::memory_order_relaxed);
  g_w24_last.store(host + uint32_t(hi) * 64 + 63, std::memory_order_relaxed);
  g_w24_globals.store(host, std::memory_order_relaxed);
  g_w24_seg.store(gta4_vr_hookb::kSiteA * 2 + 1, std::memory_order_relaxed);
  g_w24_open.store(true, std::memory_order_release);
  g_w24_gaps[W24Weapon()][W24State()].fetch_add(1, std::memory_order_relaxed);
  W24Arm();
}
// "A+" / "T-" (entry / exit of a site's bracket).
void W24SegText(int seg, char* out) {
  if (seg < 0) {
    std::snprintf(out, 4, "?");
    return;
  }
  std::snprintf(out, 4, "%s%c", gta4_vr_hookb::SiteName(seg / 2), (seg & 1) ? '-' : '+');
}
// The guest function a host symbol stands for ("sub_X" or "__imp__sub_X" -> "sub_X"); nullptr otherwise.
const char* W24Guest(const char* sym) {
  if (!sym) return nullptr;
  if (std::strncmp(sym, "__imp__sub_", 11) == 0) return sym + 7;
  if (std::strncmp(sym, "sub_", 4) == 0) return sym;
  return nullptr;
}

}  // namespace

// ik_test 23: our own known readers (the camera hook's head bone read sub_822FC408, the H0 audit) run with the armed pages
// readable so they do not end the watch; pause(true) before, pause(false) after, same thread.
void Gta4VrIkWatchPause(bool pause) {
  if (g_watch_mode.load(std::memory_order_relaxed) != 23) return;
  WatchLock lock;
  for (int k = 0; k < 2; ++k) {
    const uintptr_t page = g_watch_armed[k].load(std::memory_order_acquire);
    if (page) mprotect(reinterpret_cast<void*>(page), kPage, pause ? PROT_READ | PROT_WRITE : PROT_NONE);
  }
}

// After the head collapse: ik_test 21 watches writes to the page of neck + 6 (the eyes stayed visible); ik_test 22
// cycles the write watch over every bone of [neck + 2, clavicle) (one target per arm, the hit's own bone is logged);
// ik_test 23 makes the pages of [neck, clavicle) unreadable until the next skeleton update of the player (one frame)
// and records the first reader per arm (disarmed at the next update's entry: counted as unread).
void ArmFaceWatch(uint8_t* base, uint32_t skeleton) {
  using namespace gta4_quest_vr;
  const int mode = TestMode();
  if (mode != 21 && mode != 22 && mode != 23) return;
  const int32_t neck = g_ik_index[kIkNeck].load(std::memory_order_relaxed);
  const int32_t clavicle = g_ik_index[kIkArm0].load(std::memory_order_relaxed);
  const uint32_t globals = Load32(base + skeleton + 20);
  if (neck < 0 || !globals) return;
  const uintptr_t host = reinterpret_cast<uintptr_t>(base + globals);
  if (mode == 21) {
    const uintptr_t matrix = host + uint32_t(neck + 6) * 64;
    ArmWatch(matrix, matrix, PROT_READ, 21, neck + 6, host, 32);
  } else if (mode == 22) {
    if (clavicle <= neck + 2 || clavicle - neck > 48) return;
    static uint32_t next = 0;  // skeleton hook of the player only
    const int32_t target = neck + 2 + int32_t(next % uint32_t(clavicle - neck - 2));
    const uintptr_t matrix = host + uint32_t(target) * 64;
    if (ArmWatch(matrix, matrix + 63, PROT_READ, 22, target, host, kWatchRecords)) ++next;
  } else {
    if (clavicle <= neck || clavicle - neck > 48 || !g_head_collapsed.load(std::memory_order_relaxed)) return;
    if (ArmWatch(host + uint32_t(neck) * 64, host + uint32_t(clavicle) * 64 - 1, PROT_NONE, 23, neck, host,
                 kWatchRecords))
      g_read_armed.fetch_add(1, std::memory_order_relaxed);
  }
}

// Camera hook (after the game's camera): arm the watch on the page of the
// player's right-hand world matrix (debug.gta4.ik_test 20).
void Gta4VrIkArmWatch(uint8_t* base) {
  using namespace gta4_quest_vr;
  if (TestMode() != 20) return;
  const uint32_t skeleton = g_player_skeleton.load(std::memory_order_relaxed);
  const int32_t hand = g_ik_index[kIkRHand].load(std::memory_order_relaxed);
  if (!skeleton || hand < 0) return;
  const uintptr_t host = reinterpret_cast<uintptr_t>(base + Load32(base + skeleton + 20));
  const uintptr_t matrix = host + uint32_t(hand) * 64;
  ArmWatch(matrix, matrix, PROT_READ, 20, hand, host, 32);
}
// Cheats tick: log the recorded accesses (the bone is the hit address's own, relative to the watched skeleton).
void Gta4VrIkLogWatch() {
  static int logged = 0;
  const int n = std::min(g_watch_count.load(std::memory_order_relaxed), kWatchRecords);
  for (; logged < n; ++logged) {
    const WatchRecord& r = g_watch_rec[logged];
    if (!r.ready.load(std::memory_order_acquire)) break;
    Dl_info pc{}, lr{};
    dladdr(reinterpret_cast<void*>(r.pc), &pc);
    dladdr(reinterpret_cast<void*>(r.lr), &lr);
    const long bone = r.globals && r.addr >= r.globals ? long((r.addr - r.globals) / 64) : -1L;
    if (r.mode == 24) {
      // IK4 hook B: one line per hit. fn = the first guest function (sub_X) among pc, then the frame records; chain =
      // the hit bone is one of the right chain's bones (this update's snapshot rig); the validator reads "fn" and
      // "chain".
      int chain = 0;
      {
        std::lock_guard<std::mutex> lock(g_hb.mu);
        const gta4_vr_hookb::ArmSnap& s = g_hb.snap[1];
        for (int k = 0; s.valid && k < s.n; ++k) chain |= long(s.rig.abs[k]) == bone ? 1 : 0;
      }
      const char* fn = W24Guest(pc.dli_sname);
      char frames[400];
      int len = 0;
      frames[0] = 0;
      for (int k = 0; k < r.nframes && len >= 0 && len < int(sizeof frames) - 64; ++k) {
        Dl_info f{};
        dladdr(reinterpret_cast<void*>(r.frames[k]), &f);
        if (!fn) fn = W24Guest(f.dli_sname);
        len += std::snprintf(frames + len, sizeof frames - size_t(len), " %s+0x%lx", f.dli_sname ? f.dli_sname : "?",
                             (unsigned long)(r.frames[k] - uintptr_t(f.dli_saddr)));
      }
      char seg[4];
      W24SegText(r.seg, seg);
      __android_log_print(ANDROID_LOG_WARN, "GTA4Ik",
                          "watch24 w %d t6 %d upd %u seg %s site %s tid %d bone %ld chain %d fn %s | pc %s+0x%lx lr "
                          "%s+0x%lx | fp%s",
                          r.weapon, r.t6, r.upd, seg, r.site >= 0 ? gta4_vr_hookb::SiteName(r.site) : "-", r.tid, bone,
                          chain, fn ? fn : "?", pc.dli_sname ? pc.dli_sname : "?",
                          (unsigned long)(r.pc - uintptr_t(pc.dli_saddr)), lr.dli_sname ? lr.dli_sname : "?",
                          (unsigned long)(r.lr - uintptr_t(lr.dli_saddr)), r.nframes ? frames : " none");
      continue;
    }
    const int32_t neck = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkNeck].load(std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Ik",
                        "watch %d: pc %s+0x%lx lr %s+0x%lx | ik_test %d %s tid %d bone %ld (neck%+ld) target %d",
                        logged, pc.dli_sname ? pc.dli_sname : "?", (unsigned long)(r.pc - uintptr_t(pc.dli_saddr)),
                        lr.dli_sname ? lr.dli_sname : "?", (unsigned long)(r.lr - uintptr_t(lr.dli_saddr)), r.mode,
                        r.mode == 23 ? "access" : "write", r.tid, bone, neck >= 0 && bone >= 0 ? bone - long(neck) : 0L,
                        r.target);
  }
  static int64_t next_log = 0;
  const int64_t now = SteadyMs();
  if (TestMode() == 23 && now >= next_log) {
    next_log = now + 5000;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Ik",
                        "read watch (ik_test 23): armed %u frames, unread until the next update %u, records %d",
                        g_read_armed.load(std::memory_order_relaxed), g_read_unread.load(std::memory_order_relaxed),
                        std::min(g_watch_count.load(std::memory_order_relaxed), kWatchRecords));
  }
  // ik_test 24: the gap counters (cumulative) per (weapon, aim state) with gaps: gaps = gaps opened, armed = arms (one per
  // gap and per re-arm outside the brackets), hits = writes recorded outside a bracket (the cap), in = hits inside one,
  // end W / end A = gaps that closed still armed with no hit since the last arm, at the placement / at the next update.
  static int64_t next_w24 = 0;
  if (TestMode() == 24 && now >= next_w24) {
    next_w24 = now + 5000;
    for (int w = 0; w < kW24Weapons; ++w)
      for (int st = 0; st < 2; ++st) {
        const uint32_t gaps = g_w24_gaps[w][st].load(std::memory_order_relaxed);
        if (!gaps) continue;
        __android_log_print(ANDROID_LOG_WARN, "GTA4Ik",
                            "watch24 sum w %d t6 %d: gaps %u armed %u hits %u in %u end W %u end A %u%s", w, st, gaps,
                            g_w24_armed[w][st].load(std::memory_order_relaxed),
                            g_w24_hits[w][st].load(std::memory_order_relaxed),
                            g_w24_hits_in[w][st].load(std::memory_order_relaxed),
                            g_w24_end_w[w][st].load(std::memory_order_relaxed),
                            g_w24_end_a[w][st].load(std::memory_order_relaxed),
                            gta4_vr_hookb::g_mode.load(std::memory_order_relaxed) == 1 ? "" : " (hookb not 1: off)");
      }
  }
  HookBLogTick();  // IK4 hook B: the 5 s census lines (nothing while vr_arm_hookb is 0 and no counts are left)
}

// ---- HEAD-HIDE H0 audit (debug.gta4.vr_head_audit 1) ---------------------------------
// Counts the bones of the published collapse range that are NOT collapsed (head::AuditCollapsed: an axis > 1 cm or an
// origin > 1 cm from the neck pivot) at two sites: the camera hook right after the game's camera (site "camera") and the
// entry of the player's skeleton update before the engine rebuilds the matrices (site "update": what the frame drew).
// Logged: every escape (at most 2 lines/s), every check during a 3 s burst after a trigger (head::AuditTriggers: stick
// release after walking back, ped heading turn > 90 deg/s, XR session-state change), a 5 s summary.
namespace {
std::atomic<int> g_audit_on{0};
std::atomic<int64_t> g_audit_next_read{0};
std::atomic<int64_t> g_audit_burst_until{0};
std::atomic<uint32_t> g_audit_burst_bits{0};
struct AuditSiteStats {
  std::atomic<uint32_t> checks{0}, escaped_checks{0}, escaped_bones{0}, no_range{0}, stale{0};
};
AuditSiteStats g_audit_site[2];
const char* const kAuditSite[2] = {"camera", "update"};

bool AuditOn() {
  const int64_t now = SteadyMs();
  if (now >= g_audit_next_read.load(std::memory_order_relaxed)) {
    g_audit_next_read.store(now + 500, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    g_audit_on.store(__system_property_get("debug.gta4.vr_head_audit", text) > 0 ? std::atoi(text) : 0,
                     std::memory_order_relaxed);
  }
  return g_audit_on.load(std::memory_order_relaxed) != 0;
}

void AuditHead(uint8_t* base, int site) {
  using namespace gta4_quest_vr;
  AuditSiteStats& st = g_audit_site[site];
  const int64_t now = SteadyMs();
  const bool burst = now < g_audit_burst_until.load(std::memory_order_relaxed);
  static std::atomic<int> burst_lines{0};
  static std::atomic<int64_t> next_escape_log{0};
  if (!burst) burst_lines.store(0, std::memory_order_relaxed);
  const uint64_t range = g_collapse_range.load(std::memory_order_acquire);
  if (!range) {
    st.no_range.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t skeleton = g_player_skeleton.load(std::memory_order_relaxed);
  const int32_t neck = g_ik_index[kIkNeck].load(std::memory_order_relaxed);
  const uint32_t globals = skeleton ? Load32(base + skeleton + 20) : 0;
  const uint32_t lo = gta4_vr_body::head::CollapseLo(range), hi = gta4_vr_body::head::CollapseHi(range);
  if (!globals || neck < 0 || lo != globals + uint32_t(neck) * 64) {  // another skeleton / its matrices moved
    st.stale.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const int first = neck, end = neck + int((hi - lo) / 64);
  const gta4_vr_body::head::AuditCount a =
      gta4_vr_body::head::AuditCollapsed(base + globals, first, end, first, LoadMat);
  st.checks.fetch_add(1, std::memory_order_relaxed);
  if (a.escaped) {
    st.escaped_checks.fetch_add(1, std::memory_order_relaxed);
    st.escaped_bones.fetch_add(uint32_t(a.escaped), std::memory_order_relaxed);
  }
  bool log = false;
  if (burst && burst_lines.fetch_add(1, std::memory_order_relaxed) < 400) {
    log = true;
  } else if (a.escaped && now >= next_escape_log.load(std::memory_order_relaxed)) {
    next_escape_log.store(now + 500, std::memory_order_relaxed);
    log = true;
  }
  if (!log) return;
  char idx[64] = {};
  int len = 0;
  for (int i = 0; i < a.listed && len < int(sizeof(idx)) - 8; ++i)
    len += std::snprintf(idx + len, sizeof(idx) - size_t(len), i ? ",%d" : "%d", a.idx[i]);
  __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                      "audit %s escaped %d idx[%s] of %d (bones %d..%d, far %d) axis %.3f dist %.1f cm tid %d | "
                      "burst %d trig 0x%x | collapsed %d by %.0f bflags 0x%x gate 0x%x",
                      kAuditSite[site], a.escaped, idx, a.checked, first, end, a.far, a.max_axis, a.max_dist * 100.0f,
                      int(gettid()), int(burst), g_audit_burst_bits.load(std::memory_order_relaxed),
                      int(g_head_collapsed.load(std::memory_order_relaxed)),
                      g_body_yaw_deg.load(std::memory_order_relaxed), g_body_yaw_flags.load(std::memory_order_relaxed),
                      g_body_yaw_gate.load(std::memory_order_relaxed));
}

// The player's skeleton update entry, before the engine rebuilds the world matrices: ik_test 23's one-frame read watch
// ends here (unread = nobody read the collapsed head since HideHead), then the update-site audit.
void BeforePlayerSkeletonUpdate(uint8_t* base) {
  if (g_watch_mode.load(std::memory_order_relaxed) == 23 && WatchArmed() && DisarmWatch())
    g_read_unread.fetch_add(1, std::memory_order_relaxed);
  if (AuditOn()) AuditHead(base, 1);
}
}  // namespace

// Camera hook, right after __imp__sub_8223C288 (game thread): the triggers, the camera-site audit and the 5 s summary.
// session_changes / session_state: HeadPose::session_changes / session_state (the XR thread's session-state events).
void Gta4VrHeadAuditCamera(uint8_t* base, uint32_t session_changes, int session_state) {
  using namespace gta4_quest_vr;
  if (!AuditOn()) return;
  static gta4_vr_body::head::AuditTriggers trig;  // camera hook only
  static int64_t next_summary = 0;
  const int64_t now = SteadyMs();
  float sticks[4];
  quest_xr::Sticks(sticks);
  Anchor anchor;
  const bool on_foot =
      PlayerAnchor(base, PedPointer(base, g_player_ped.load(std::memory_order_relaxed)), &anchor) && !anchor.vehicle;
  const float heading = on_foot ? std::atan2(anchor.f[1], anchor.f[0]) : 0.0f;
  const uint32_t bits = trig.Step(double(now), sticks[0], sticks[1], on_foot, heading, session_changes);
  if (bits) {
    g_audit_burst_until.store(int64_t(trig.burst_until), std::memory_order_relaxed);
    g_audit_burst_bits.store(trig.last_bits, std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                        "audit trigger%s%s%s: stick %.2f %.2f, ped heading turn %.0f deg/s (on foot %d), xr session "
                        "state %d (changes %u) | by %.0f w %.2f bflags 0x%x | burst 3 s",
                        (bits & gta4_vr_body::head::kTrigStickRelease) ? " stick-release" : "",
                        (bits & gta4_vr_body::head::kTrigTurn) ? " turn" : "",
                        (bits & gta4_vr_body::head::kTrigFocus) ? " focus" : "", sticks[0], sticks[1],
                        trig.last_turn_dps, int(on_foot), session_state, session_changes,
                        g_body_yaw_deg.load(std::memory_order_relaxed), g_body_yaw_weight.load(std::memory_order_relaxed),
                        g_body_yaw_flags.load(std::memory_order_relaxed));
  }
  Gta4VrIkWatchPause(true);  // ik_test 23: the audit is our own reader (nothing otherwise)
  AuditHead(base, 0);
  Gta4VrIkWatchPause(false);
  if (now >= next_summary) {
    next_summary = now + 5000;
    AuditSiteStats& c = g_audit_site[0];
    AuditSiteStats& u = g_audit_site[1];
    __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                        "audit 5 s: camera checks %u escaped %u (bones %u) no range %u stale %u | update checks %u "
                        "escaped %u (bones %u) no range %u stale %u | hide ok %u fail %u (why 0x%x) | xr session %d "
                        "(changes %u)",
                        c.checks.exchange(0), c.escaped_checks.exchange(0), c.escaped_bones.exchange(0),
                        c.no_range.exchange(0), c.stale.exchange(0), u.checks.exchange(0), u.escaped_checks.exchange(0),
                        u.escaped_bones.exchange(0), u.no_range.exchange(0), u.stale.exchange(0), g_hide_ok.exchange(0),
                        g_hide_fail.exchange(0), g_hide_fail_why.exchange(0), session_state, session_changes);
  }
}

// CUTSCENE FP: the head collapse on the cutscene's own Niko (a CCutsceneObject of the player's model; the player ped is
// hidden in cutscenes) while CUTSCENES FIRST PERSON rides on his head (camera hook: quest_cutscene::g_cs_skeleton /
// g_cs_collapse, bone indices of his skeleton data). Called by the skeleton update hook below (bones = his globals
// skel+20) and by the matrix set hook (gta4_vr_head_hide.cpp sub_828CB038, before the build reads the bone buffer: a
// late writer between the update and the build cannot bring the head back). Whenever `bones` are his world globals
// (skel+20) the uncollapsed head is stored first as the next camera frame's eye (else the camera would only find a
// collapsed head and hold one frozen eye). The HideHead rule (xr_cutscene_logic.h CollapseHeadBones); fail closed (the
// head is drawn) on a bad range, counted.
void Gta4VrCsNikoCollapse(uint8_t* base, uint32_t skeleton, uint32_t bones, bool update_site) {
  namespace cs = quest_cutscene;
  if (!cs::g_cs_collapse.load(std::memory_order_relaxed)) return;
  const uint32_t data = Load32(base + skeleton + 4);
  int count = 0;
  if (data && data < 0xF0000000u) count = int(uint32_t(base[data + 20]) << 8 | base[data + 21]);
  const int neck = cs::g_cs_neck.load(std::memory_order_relaxed);
  const int head = cs::g_cs_head.load(std::memory_order_relaxed);
  const int clav = cs::g_cs_clav.load(std::memory_order_relaxed);
  if (!bones || bones >= 0xF0000000u || !cs::CollapseRangeValid(neck, head, clav, count)) {
    cs::g_cs_collapse_fail.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  uint8_t* g = base + bones;
  if (bones == Load32(base + skeleton + 20)) {  // world globals: store the head before the collapse
    const cs::V3 hp = cs::BoneAt(g, head), np = cs::BoneAt(g, neck);
    if (cs::Finite(hp) && cs::Finite(np) && !cs::HeadCollapsed(hp, np)) {
      cs::g_cs_head_world[0].store(hp.x, std::memory_order_relaxed);
      cs::g_cs_head_world[1].store(hp.y, std::memory_order_relaxed);
      cs::g_cs_head_world[2].store(hp.z, std::memory_order_relaxed);
      cs::g_cs_head_skel.store(skeleton, std::memory_order_relaxed);
      cs::g_cs_head_ms.store(SteadyMs(), std::memory_order_relaxed);
    }
  }
  const int n = cs::CollapseHeadBones(g, neck, clav);
  (update_site ? cs::g_cs_collapses : cs::g_cs_set_collapses).fetch_add(1, std::memory_order_relaxed);
  cs::g_cs_collapse_bones.fetch_add(uint64_t(n), std::memory_order_relaxed);
}

// crSkeleton world matrix update (found by the write watch: the writer of the
// player's hand matrix every frame, called by sub_8285D368).
extern "C" void sub_828D5060(PPCContext& ctx, uint8_t* base) {
  const uint32_t skeleton = ctx.r3.u32;
  const bool player = skeleton && skeleton == gta4_quest_vr::g_player_skeleton.load(std::memory_order_relaxed);
  if (player) BeforePlayerSkeletonUpdate(base);  // HEAD-HIDE H0: read watch end, update-site audit
  if (player) ArmRdrBeforeUpdate(base, skeleton, ctx.r5.u32);  // This update's output + the wrist drift
  if (player) WFollowNoteSkeletonUpdate();  // The update counter (S age); off: one atomic load
  // IK4 hook B (default 0). Only an update that writes skel+20 (r5) is a census update (an update into another buffer
  // leaves the chain and this update's snapshot as they are).
  const bool hookb = player && gta4_vr_hookb::g_mode.load(std::memory_order_relaxed) > 0 &&
                     ctx.r5.u32 == Load32(base + skeleton + 20);
  if (hookb) {
    W24Close(false);     // ik_test 24: the gap of the previous update ends (no placement in between)
    HookBUpdateEntry();  // the census sequence restarts (site A entry)
  }
  __imp__sub_828D5060(ctx, base);
  AfterSkeletonWrite(base, skeleton, 4);
  // CUTSCENE FP: the cutscene Niko's head (off: one relaxed load + compare)
  if (!player && skeleton && skeleton == quest_cutscene::g_cs_skeleton.load(std::memory_order_relaxed))
    Gta4VrCsNikoCollapse(base, skeleton, Load32(base + skeleton + 20), true);
  if (player) {
    // LOCO-BACKWARD: the visible body yaw first (RDR1 order: body yaw, then the head point / arm IK from the rotated
    // globals; the doc's "StoreHeadLocal -> yaw" order is corrected), then the head point, the wheel fit (car
    // only: the yaw gate is closed in a vehicle), the arm IK and the head collapse.
    ApplyBodyYaw(base, skeleton);
    StoreHeadLocal(base, skeleton);
    ArmRdrHeadLock(base, skeleton);  // Step 7W: after StoreHeadLocal (the camera's head is unshifted); OFF: returns
    Gta4VrDriveSkeleton(base, skeleton);  // Samples the ANIMATED hands for the wheel fit: before the arm IK
    Gta4VrCarRigid(base, skeleton);  // Torso held in the vehicle frame (after the raw head point / wheel fit)
    ApplyArmIk(base, skeleton);
    HideHead(base, skeleton);
    ArmFaceWatch(base, skeleton);
    if (hookb) {
      HookBAfterUpdate(base, skeleton);  // site A exit: the chain is ours (clean) when this update has a snapshot
      HookBWatchOpen(base, skeleton);    // ik_test 24 (with vr_arm_hookb 1): the gap watch opens
    }
  }
}

// ---- IK4 hook B (gta4_vr_arm_hookb.h / .inc): the census brackets and the write sites. vr_arm_hookb 0 (default):
// each override is one relaxed atomic load, then the game's function. The sites and their callers are cited in
// gta4_vr_arm_hookb.h (read from the generated code; not run on the device).
#define GTA4_HOOKB_OFF() (gta4_vr_hookb::g_mode.load(std::memory_order_relaxed) <= 0)
// L: leg IK under the ped's IK manager (mgr = ped + 2784).
extern "C" void sub_8235BFB8(PPCContext& ctx, uint8_t* base) {
  if (GTA4_HOOKB_OFF()) {
    __imp__sub_8235BFB8(ctx, base);
    return;
  }
  HookBMgrSite(ctx, base, gta4_vr_hookb::kSiteL, [](PPCContext& c, uint8_t* b) { __imp__sub_8235BFB8(c, b); });
}
// M: the IK manager (mgr->vtbl[+8], GUESS from sub_822FF960); T, X and R run inside it.
extern "C" void sub_8235C088(PPCContext& ctx, uint8_t* base) {
  if (GTA4_HOOKB_OFF()) {
    __imp__sub_8235C088(ctx, base);
    return;
  }
  HookBMgrSite(ctx, base, gta4_vr_hookb::kSiteM, [](PPCContext& c, uint8_t* b) { __imp__sub_8235C088(c, b); });
}
// T: torso "point gun" IK (ends with a partial update P).
extern "C" void sub_82355890(PPCContext& ctx, uint8_t* base) {
  if (GTA4_HOOKB_OFF()) {
    __imp__sub_82355890(ctx, base);
    return;
  }
  HookBMgrSite(ctx, base, gta4_vr_hookb::kSiteT, [](PPCContext& c, uint8_t* b) { __imp__sub_82355890(c, b); });
}
// X: sub_82354A08 (only when *(mgr+240) & 1; two partial updates inside). Measured only.
extern "C" void sub_82354A08(PPCContext& ctx, uint8_t* base) {
  if (GTA4_HOOKB_OFF()) {
    __imp__sub_82354A08(ctx, base);
    return;
  }
  HookBMgrSite(ctx, base, gta4_vr_hookb::kSiteX, [](PPCContext& c, uint8_t* b) { __imp__sub_82354A08(c, b); });
}
// R: roll bones. Measured only.
extern "C" void sub_82354588(PPCContext& ctx, uint8_t* base) {
  if (GTA4_HOOKB_OFF()) {
    __imp__sub_82354588(ctx, base);
    return;
  }
  HookBMgrSite(ctx, base, gta4_vr_hookb::kSiteR, [](PPCContext& c, uint8_t* b) { __imp__sub_82354588(c, b); });
}
// P: crSkeleton partial update from a start bone (player skeleton only).
extern "C" void sub_828D5D90(PPCContext& ctx, uint8_t* base) {
  if (GTA4_HOOKB_OFF()) {
    __imp__sub_828D5D90(ctx, base);
    return;
  }
  HookBPartial(ctx, base, [](PPCContext& c, uint8_t* b) { __imp__sub_828D5D90(c, b); });
}
#undef GTA4_HOOKB_OFF
// C: gta4_vr_head_hide.cpp's sub_828CB038 (player skeleton, before the game's matrix set build; mode > 0 only).
void Gta4VrHookBMatrixSet(uint8_t* base, uint32_t skeleton, uint32_t lr) { HookBMatrixSet(base, skeleton, lr); }

// The weapon object's per-frame update (G18:12361; reached only through the function table: virtual).
// debug.gta4.vr_arm_wfollow 0 (default): the game's function only; 1: measure the placement against our wrist; 2:
// re-place the player's weapon on our wrist.
// PHONE IN THE HAND IN A VEHICLE (gta4_vr_car_phone.h): the game's own placement (the live right wrist = our arm IK, the
// phone's own offsets); none of the weapon follow / left hand / throw paths. Read only: is it at the wrist, is it visible.
namespace {
gta4_vr_armik::Vec3 g_phone_rel{};  // the object in the wrist's frame at its last placement (statistics)
std::atomic<bool> g_phone_rel_ok{false};
bool CarPhoneRel(const uint8_t* base, uint32_t obj, gta4_vr_armik::Vec3* rel) {
  using namespace gta4_quest_vr;
  gta4_vr_armik::Mat34 w, h;
  if (!armrdr::GuestPtr(obj) || !gta4_vr_wprobe::WeaponMatrix(base, obj, &w) ||
      !WfHand(base, g_player_skeleton.load(std::memory_order_relaxed), g_ik_index[kIkRHand].load(std::memory_order_relaxed), &h))
    return false;
  const float d[3] = {w.d.x - h.d.x, w.d.y - h.d.y, w.d.z - h.d.z};
  const auto dot = [&](const gta4_vr_armik::Vec3& v) { return d[0] * v.x + d[1] * v.y + d[2] * v.z; };
  *rel = {dot(h.a), dot(h.b), dot(h.c)};
  return true;
}
void CarPhonePlaced(const uint8_t* base, uint32_t obj) {
  namespace cp = gta4_vr_carphone;
  gta4_vr_armik::Vec3 rel;
  if (!CarPhoneRel(base, obj, &rel)) return;
  const float cm = 100.0f * std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
  cp::g_hand_cm.store(cm, std::memory_order_relaxed);
  g_phone_rel = rel;
  g_phone_rel_ok.store(true, std::memory_order_release);
  // the default offset is 12.4 cm from the wrist (0.115, 0.003, 0.045); at the seat instead of the hand it is farther
  if (cm < 30.0f && (Load32(base + obj + 36) & 0x04000000u)) cp::g_placed_ms.store(cp::NowMs(), std::memory_order_relaxed);
}
}  // namespace
// gta4_vr_head_hide.cpp sub_828CB038 (the player's bones are about to be skinned): did the wrist move after the placement?
void Gta4VrCarPhoneSkinned(const uint8_t* base) {
  namespace cp = gta4_vr_carphone;
  const uint32_t obj = cp::InHand() ? cp::g_prop.load(std::memory_order_relaxed) : 0u;
  gta4_vr_armik::Vec3 rel;
  if (!obj || !g_phone_rel_ok.load(std::memory_order_acquire) || !CarPhoneRel(base, obj, &rel)) return;
  const float x = rel.x - g_phone_rel.x, y = rel.y - g_phone_rel.y, z = rel.z - g_phone_rel.z;
  const float mm = 1000.0f * std::sqrt(x * x + y * y + z * z);
  if (mm > cp::g_drift_mm.load(std::memory_order_relaxed)) cp::g_drift_mm.store(mm, std::memory_order_relaxed);
}
extern "C" void sub_823270D0(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj = ctx.r3.u32;
  if (gta4_vr_carphone::IsProp(obj)) [[unlikely]] {
    const bool skipped = (Load32(base + obj + 36) & 0x80000000u) != 0;  // placed elsewhere (sub_823D6EE8): the call places nothing
    // a left-hand bit left over from a drive-by would put it on the left bone
    const uint32_t ped = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
    const uint32_t f624 = armrdr::GuestPtr(ped) ? Load32(base + ped + 624) : 0u;
    if (f624 & 0x40000000u) gta4_vr_guest::Store(base, ped + 624, f624 & ~0x40000000u);
    __imp__sub_823270D0(ctx, base);
    if (!skipped) CarPhonePlaced(base, obj);
    return;
  }
  WFollowWeaponUpdate(ctx, base);
}
// the second placement of the same weapon (G25:17043, called directly by sub_822F3C90 G16:22852; it sets *(obj+36)
// bit 31, which makes sub_823270D0 skip its placement). 0 (default): the game's function only;
// 1: measured; 3: re-placed on our wrist too (2 re-places at sub_823270D0 only).
extern "C" void sub_823D6EE8(PPCContext& ctx, uint8_t* base) {
  if (gta4_vr_carphone::InHand() && gta4_vr_carphone::IsProp(Load32(base + ctx.r3.u32 + 20))) [[unlikely]] {
    const uint32_t obj = Load32(base + ctx.r3.u32 + 20);
    __imp__sub_823D6EE8(ctx, base);
    CarPhonePlaced(base, obj);
    return;
  }
  WFollowHandPlace(ctx, base);
}
// Render check: count the game's other bone-1232 weapon users (gta4_vr_arm_wfollow.h g_diag_*), nothing else.
extern "C" void sub_82174F30(PPCContext& ctx, uint8_t* base) {
  wf::g_diag_f30.fetch_add(1, std::memory_order_relaxed);
  __imp__sub_82174F30(ctx, base);
}
thread_local bool t_wpn_in_e4a0 = false;
extern "C" void sub_8217E4A0(PPCContext& ctx, uint8_t* base) {
  wf::g_diag_e4a0.fetch_add(1, std::memory_order_relaxed);
  t_wpn_in_e4a0 = true;
  __imp__sub_8217E4A0(ctx, base);
  t_wpn_in_e4a0 = false;
}
// The weapon grip offset (hand matrix x the model's grip bone -> the weapon matrix; r3 model, r4 obj, r5 hand, r6 out,
// r7 selector). Inside sub_8217E4A0 only, with the weapon in the left hand / flying: the out = the object's matrix.
extern "C" void sub_8226A180(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj = ctx.r4.u32, out = ctx.r6.u32;
  __imp__sub_8226A180(ctx, base);
  if (!t_wpn_in_e4a0 || wf::g_draw_fix.load(std::memory_order_relaxed) <= 0) return;
  if (!wf::g_left_hold.load(std::memory_order_relaxed) && !wf::g_toss_fly.load(std::memory_order_relaxed)) return;
  gta4_vr_armik::Mat34 w;
  if (!armrdr::GuestPtr(obj) || !armrdr::GuestPtr(out) || !gta4_vr_wprobe::WeaponMatrix(base, obj, &w) ||
      !gta4_vr_wprobe::Orthonormal(w, 5e-2f))
    return;
  armrdr::StoreMat34BE(base + out, w);
  wf::g_draw_fixed.fetch_add(1, std::memory_order_relaxed);
}
extern "C" void sub_822C22F8(PPCContext& ctx, uint8_t* base) {
  wf::g_diag_c22.fetch_add(1, std::memory_order_relaxed);
  __imp__sub_822C22F8(ctx, base);
}
extern "C" void sub_826259E0(PPCContext& ctx, uint8_t* base) {
  wf::g_diag_259e.fetch_add(1, std::memory_order_relaxed);
  __imp__sub_826259E0(ctx, base);
}
// Render check: which entity sits at the RIGHT wrist while the weapon object (ped+660) is elsewhere? Scans the two
// pools sub_8225DA00 walks (*0x831D5388: objects, vtbl+272; *0x831D5398: sub_826259E0's entities with +280 / +912) for
// entries whose matrix position is < 0.35 m from the right wrist (read only, the game thread). Text into out.
void Gta4VrWeaponScan(const uint8_t* base, char* out, size_t n) {
  using namespace gta4_quest_vr;
  out[0] = 0;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  gta4_vr_armik::Mat34 r;
  if (!armrdr::GuestPtr(ped) ||
      !WfHand(base, g_player_skeleton.load(std::memory_order_relaxed), wf::g_right_bone.load(std::memory_order_relaxed), &r)) {
    std::snprintf(out, n, "no ped / wrist");
    return;
  }
  const uint32_t obj660 = armrdr::Be32(base + ped + wf::kPedWeaponObject);
  size_t m = size_t(std::snprintf(out, n, "ped %08x +660 %08x +280 %08x +912 %u |", ped, obj660, armrdr::Be32(base + ped + 280),
                                  unsigned(base[ped + 912])));
  const uint32_t pools[2] = {0x831D5388u, 0x831D5398u};
  for (int p = 0; p < 2 && m < n - 64; ++p) {
    const uint32_t pool = armrdr::Be32(base + pools[p]);
    if (!armrdr::GuestPtr(pool)) continue;
    const uint32_t ebase = armrdr::Be32(base + pool), flags = armrdr::Be32(base + pool + 4);
    const uint32_t count = std::min<uint32_t>(armrdr::Be32(base + pool + 8), 8192u), size = armrdr::Be32(base + pool + 12);
    if (!armrdr::GuestPtr(ebase) || !armrdr::GuestPtr(flags) || size == 0 || size > 0x4000) continue;
    unsigned near = 0;
    for (uint32_t i = 0; i < count && m < n - 64; ++i) {
      if (base[flags + i] & 0x80) continue;
      const uint32_t e = ebase + i * size, mp = armrdr::Be32(base + e + 32);
      if (!armrdr::GuestPtr(mp)) continue;
      const float dx = armrdr::BeF(base + mp + 48) - r.d.x, dy = armrdr::BeF(base + mp + 52) - r.d.y,
                  dz = armrdr::BeF(base + mp + 56) - r.d.z, d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (!(d < 0.35f)) continue;
      ++near;
      m += size_t(std::snprintf(out + m, n - m, " p%d %08x d %.2f kind %u own %08x%s", p, e, double(d),
                                unsigned(WfBe16(base + e + 482) & 15u), armrdr::Be32(base + e + 444),
                                e == obj660 ? " =660" : e == ped ? " =PED" : ""));
    }
    m += size_t(std::snprintf(out + m, n - m, " | pool%d n %u near %u", p, count, near));
  }
}
// Render check (the holsters' probe, read only): the player's weapon object position (*(obj+32) row 3) and the right /
// left wrist globals of the player skeleton now. False = no weapon object / no skeleton / no wrist indices.
bool Gta4VrWeaponWhere(const uint8_t* base, float obj[3], float rw[3], float lw[3]) {
  using namespace gta4_quest_vr;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  if (!armrdr::GuestPtr(ped)) return false;
  const uint32_t o = armrdr::Be32(base + ped + wf::kPedWeaponObject);
  gta4_vr_armik::Mat34 w, r, l;
  const uint32_t skel = g_player_skeleton.load(std::memory_order_relaxed);
  if (!armrdr::GuestPtr(o) || !gta4_vr_wprobe::WeaponMatrix(base, o, &w) ||
      !WfHand(base, skel, wf::g_right_bone.load(std::memory_order_relaxed), &r) ||
      !WfHand(base, skel, wf::g_left_bone.load(std::memory_order_relaxed), &l))
    return false;
  obj[0] = w.d.x, obj[1] = w.d.y, obj[2] = w.d.z;
  rw[0] = r.d.x, rw[1] = r.d.y, rw[2] = r.d.z;
  lw[0] = l.d.x, lw[1] = l.d.y, lw[2] = l.d.z;
  return true;
}

// Matrix from Euler angles (out r3: rotation rows only, +0..+40). After the head collapse the
// eyes' look-at writes their world rotation with it again at full size: the eyes were drawn
// full size at the neck, visible looking down (found with debug.gta4.ik_test 21). A write
// into a collapsed bone is scaled back down (the range is read as one word,
// gta4_vr_body_logic.h head::InCollapseRange).
extern "C" void sub_82225208(PPCContext& ctx, uint8_t* base) {
  const uint32_t out = ctx.r3.u32;
  __imp__sub_82225208(ctx, base);
  if (!gta4_vr_body::head::InCollapseRange(g_collapse_range.load(std::memory_order_acquire), out)) return;
  uint8_t* m = base + out;
  for (int k = 0; k < 12; ++k) {
    if ((k & 3) == 3) continue;
    uint8_t* p = m + (k / 4) * 16 + (k & 3) * 4;
    StoreF(p, LoadF(p) * 1e-3f);
  }
  g_eye_rescales.fetch_add(1, std::memory_order_relaxed);
}

// The last arm solve for the camera hook's GTA4Body log: per arm (left, right) wanted distance, a + b, out of reach (cm).
void Gta4VrIkStats(float out[6]) {
  for (int arm = 0; arm < 2; ++arm)
    for (int i = 0; i < 3; ++i) out[arm * 3 + i] = g_ik_stat[arm][i].load(std::memory_order_relaxed);
}

// What the arm IK did with each arm in the car (GTA4Wheel log, gta4_vr_drive.cpp): mode 0 animated, 1 controller, 2 rim
// (the clip's hand), 3 rim synthetic, 4 rim design; open: the arm weight, the clip gate, the held hand's max |visible
// wheel - solver| (deg) and the hold / clip-off update counts since the last read (reset here).
void Gta4VrIkCarStats(gta4_vr_drive::CarIkStats* out) {
  for (int arm = 0; arm < 2; ++arm) {
    out->mode[arm] = g_car_mode[arm].load(std::memory_order_relaxed);
    out->open[arm] = g_car_open[arm].load(std::memory_order_relaxed);
    out->w[arm] = g_car_w[arm].load(std::memory_order_relaxed);
    out->clip[arm] = g_car_clip[arm].load(std::memory_order_relaxed);
    out->div_deg[arm] = g_car_div[arm].exchange(0.0f, std::memory_order_relaxed);
    out->clip_off[arm] = g_car_clipoff[arm].exchange(0, std::memory_order_relaxed);
    out->sock_deg[arm] = g_car_sock[arm].exchange(NAN, std::memory_order_relaxed);
    out->sockdev_deg[arm] = g_car_sockdev[arm].exchange(0.0f, std::memory_order_relaxed);
    out->twist_deg[arm] = g_car_twist[arm].exchange(0.0f, std::memory_order_relaxed);
  }
  out->hold_frames = g_car_hold.exchange(0, std::memory_order_relaxed);
}

// Hook statistics for the log (called by the cheats tick).
uint32_t Gta4VrIkHits(int hook) {
  if (hook == 6) return g_eye_rescales.exchange(0);
  return hook == 5 ? g_ik_applied.exchange(0) : g_hits[hook % 5].exchange(0);
}

// sub_8285D170(count, objects, wait_all) waits on `count` job objects: it
// copies their handles (object+156) into a 276-entry stack buffer. Taller eye
// frames (aspect below ~1.27, e.g. square) give 300 jobs in one wait (logged:
// count 300, all objects valid): the copy ran past the buffer and the game
// crashed ~30 s after launch. A wait-all over more than 256 objects is split
// into waits of at most 256 (same result: all of them signalled).
extern "C" void sub_8285D170(PPCContext& ctx, uint8_t* base) {
  const int32_t count = int32_t(ctx.r3.u32);
  const uint32_t array = ctx.r4.u32;
  const uint32_t wait_all = ctx.r5.u32 & 0xFF;
  constexpr int32_t kChunk = 256;
  if (count <= kChunk || !wait_all) {
    __imp__sub_8285D170(ctx, base);
    return;
  }
  static std::atomic<uint32_t> split{0};
  if ((split.fetch_add(1, std::memory_order_relaxed) & 1023) == 0)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "job wait of %d objects split", count);
  const uint32_t r5 = ctx.r5.u32;
  for (int32_t done = 0; done < count; done += kChunk) {
    ctx.r3.u64 = uint64_t(std::min(kChunk, count - done));
    ctx.r4.u64 = array + uint32_t(done) * 4u;
    ctx.r5.u64 = r5;
    __imp__sub_8285D170(ctx, base);
  }
}
