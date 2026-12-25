// Vr-wpn3: scripted Touch controllers at the OpenXR layer.
//
// Why: drove the holsters brain directly (debug.gta4.vr_holsters_test) for one hand. The arm IK, the weapon placement,
// the throw tape and the pad all kept reading the real controllers (lying on the desk: not tracked), so the test passed
// while a player with real Touch controllers saw the faults. This header replaces what the OpenXR runtime returns - the
// grip pose per hand (xrLocateSpace in VIEW and in LOCAL), its validity, the grip / trigger analogs and the left stick
// (xrGetActionState*) - so every consumer reads the script exactly where it reads a player's hands: head.hand_*
// (holsters, g_hands -> arm IK -> weapon placement, toss map), the C9 LOCAL tape (throw velocity), TouchPad::Read (grip
// mask, triggers, LB / RB, the stick).
//
// setprop debug.gta4.xr_hand_script <name>   (quest_xr.cpp: read twice a second through quest_test_prop::LaunchBaseline;
// a NEW value restarts the script at t = 0, "" / "off" = the real controllers again; a script ends holding its last key
// for kHoldAfterMs, then the real controllers return). Names: Scripts() below.
//
// The body frame of a script: x right, y up, z back (OpenXR axes), metres, yawed by the head's yaw LATCHED at the script
// start, positioned like the holsters' sockets (gta4_vr_holsters_logic.h updateBody: neck = head + R_head (0, -.10, .08),
// a socket = neck + R_yaw (right, up + .10, -(forward + .08))): a key at (right, up, -forward) of a socket spec lies on
// that socket for any head pitch. Orientation: the grip's aim (DefaultAimInGrip (0, -.7071, -.7071)) pointed by yaw (+ =
// left) and pitch (+ = up) in the body frame, then rolled about the aim.
//
// Pure, std only (host test quest/xr/tests/quest_hand_inject_tests.cpp).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_hand_inject {

constexpr int64_t kHoldAfterMs = 1500;  // the last key is held this long after the end, then the script is over

struct Q {
  float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};
struct V {
  float x = 0.f, y = 0.f, z = 0.f;
};
inline V Add(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V Sub(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V Mul(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Q Mul(Q a, Q b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q Conj(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
inline V Rotate(Q q, V v) {
  const Q p = Mul(Mul(q, Q{v.x, v.y, v.z, 0.f}), Conj(q));
  return {p.x, p.y, p.z};
}
inline Q Axis(V axis, float rad) {
  const float s = std::sin(.5f * rad);
  return {axis.x * s, axis.y * s, axis.z * s, std::cos(.5f * rad)};
}
inline Q Normalized(Q q) {
  const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (!(n > 1e-6f)) return {};
  return {q.x / n, q.y / n, q.z / n, q.w / n};
}
constexpr float kDeg = 3.14159265f / 180.f;
constexpr float kNeckDown = .10f, kNeckBack = .08f;  // gta4_vr_holsters_logic.h kNeckDown / kNeckBack

// One key: the state of both hands from t_ms on. Positions and angles are interpolated linearly to the next key when
// `lerp` is set on the NEXT key (a motion), else they jump at the next key; grips, triggers and the stick never
// interpolate (a press is a step).
struct Hand {
  bool valid = true;
  float p[3] = {0.f, 0.f, 0.f};  // body frame (x right, y up, z back), metres
  float yaw = 0.f, pitch = 0.f, roll = 0.f;  // degrees: the aim's yaw (+ left), pitch (+ up), roll about the aim
  float grip = 0.f, trigger = 0.f;
};
struct Key {
  int32_t t_ms = 0;
  bool lerp = false;      // interpolate the poses from the previous key to this one
  const char* phase = "";  // the phase that starts at this key ("" = the previous phase goes on)
  Hand hand[2];
  float stick[2] = {0.f, 0.f};  // the left stick x, y (-1..1)
};
struct Script {
  const char* name = "";
  const Key* keys = nullptr;
  int n = 0;
};
// The state of the controllers at a time of a script.
struct Sample {
  bool active = false;  // false: the script is over (t past the last key + kHoldAfterMs) or no script
  const char* phase = "";
  int phase_index = 0;  // the key index where the current phase started
  bool valid[2] = {false, false};
  V pos[2];     // body frame
  Q rot[2];     // body frame (the grip orientation)
  float grip[2] = {0.f, 0.f}, trigger[2] = {0.f, 0.f};
  float stick[2] = {0.f, 0.f};
  bool seek = false;  // pos[1] = the published ground target (quest_xr.cpp HandInjectSample), not the key
};
// ground-pickup seek: the right hand's height over the resting weapon's grip point (RDR1 ground zone: dy -.10 .. .60
// over it, horizontal radius .35).
constexpr float kSeekAboveM = .20f;
// The grip orientation of a key hand in the body frame: q = Ry(yaw) Rx(pitch) Rz_aim(roll) Rx(45 deg). Rx(45 deg) turns
// the grip's aim (0, -.7071, -.7071) onto -z (forward); then the roll about the aim, the pitch, the yaw.
inline Q GripRot(float yaw_deg, float pitch_deg, float roll_deg) {
  const Q base = Axis({1.f, 0.f, 0.f}, 45.f * kDeg);
  const Q roll = Axis({0.f, 0.f, -1.f}, roll_deg * kDeg);
  const Q pitch = Axis({1.f, 0.f, 0.f}, pitch_deg * kDeg);
  const Q yaw = Axis({0.f, 1.f, 0.f}, yaw_deg * kDeg);
  return Normalized(Mul(yaw, Mul(pitch, Mul(roll, base))));
}
// The aim forward of a grip orientation (gta4_vr_arm_ik.h DefaultAimInGrip).
inline V AimForward(Q q) { return Rotate(q, {0.f, -.70710678f, -.70710678f}); }

inline Sample At(const Script& s, int64_t t_ms) {
  Sample o;
  if (!s.keys || s.n <= 0 || t_ms < 0) return o;
  const Key* k = s.keys;
  if (t_ms > int64_t(k[s.n - 1].t_ms) + kHoldAfterMs) return o;
  int i = 0;
  while (i + 1 < s.n && int64_t(k[i + 1].t_ms) <= t_ms) ++i;
  o.active = true;
  int ph = i;
  while (ph > 0 && !(k[ph].phase && k[ph].phase[0])) --ph;
  o.phase = k[ph].phase ? k[ph].phase : "";
  o.phase_index = ph;
  // the motion towards the next key (when that key interpolates)
  float f = 0.f;
  const Key* next = nullptr;
  if (i + 1 < s.n && k[i + 1].lerp && k[i + 1].t_ms > k[i].t_ms) {
    next = &k[i + 1];
    f = float(t_ms - k[i].t_ms) / float(k[i + 1].t_ms - k[i].t_ms);
  }
  for (int h = 0; h < 2; ++h) {
    const Hand& a = k[i].hand[h];
    o.valid[h] = a.valid;
    o.grip[h] = a.grip;
    o.trigger[h] = a.trigger;
    Hand c = a;
    if (next && next->hand[h].valid && a.valid) {
      const Hand& b = next->hand[h];
      for (int j = 0; j < 3; ++j) c.p[j] = a.p[j] + (b.p[j] - a.p[j]) * f;
      c.yaw = a.yaw + (b.yaw - a.yaw) * f;
      c.pitch = a.pitch + (b.pitch - a.pitch) * f;
      c.roll = a.roll + (b.roll - a.roll) * f;
    }
    o.pos[h] = {c.p[0], c.p[1], c.p[2]};
    o.rot[h] = GripRot(c.yaw, c.pitch, c.roll);
  }
  o.stick[0] = k[i].stick[0];
  o.stick[1] = k[i].stick[1];
  return o;
}

// The head's yaw (radians, about +y, 0 = looking along -z) from its orientation (the forward projected on the floor;
// a head looking straight down / up: its up vector's opposite).
inline float HeadYaw(Q head) {
  V f = Rotate(head, {0.f, 0.f, -1.f});
  if (f.x * f.x + f.z * f.z < .04f) {
    const V u = Rotate(head, {0.f, 1.f, 0.f});
    f = f.y < 0.f ? u : Mul(u, -1.f);
  }
  return std::atan2(-f.x, -f.z);
}
// Body frame -> OpenXR LOCAL (the frame the brain, the tape and the IK's source use), with the latched yaw.
struct Placed {
  V p;  // LOCAL
  Q q;  // LOCAL
};
inline Placed ToLocal(V head_p, Q head_q, float yaw_rad, V body_p, Q body_q) {
  const Q yaw = Axis({0.f, 1.f, 0.f}, yaw_rad);
  const V neck = Add(head_p, Rotate(head_q, {0.f, -kNeckDown, kNeckBack}));
  const V off = Rotate(yaw, {body_p.x, body_p.y + kNeckDown, body_p.z - kNeckBack});
  return {Add(neck, off), Normalized(Mul(yaw, body_q))};
}
// OpenXR LOCAL -> the head's VIEW space (what LocateHand(view_) returns: head.hand_position / hand_orientation).
inline Placed ToView(V head_p, Q head_q, const Placed& local) {
  const Q inv = Conj(head_q);
  return {Rotate(inv, Sub(local.p, head_p)), Normalized(Mul(inv, local.q))};
}

// ---- the scripts (vrc17_check.sh items 1-6) ----
// gta4_vr_holsters_logic.h kPlaceSpecs as body-frame points (right, up, -forward): right hip (.22, -.58, -.05), left hip
//   (-.22, -.58, -.05), left chest (-.15, -.34, -.16), right back (.20, -.15, +.15).
// Rest poses stay out of every zone (belt .28 with y x .75, others .18): L (-.30, -.35, -.40), R (.30, -.35, -.40).
#define QHI_H(v, x, y, z, yw, pt, g, tr) Hand{v, {x, y, z}, yw, pt, 0.f, g, tr}
#define QHI_REST_L(g) QHI_H(true, -.30f, -.35f, -.40f, 0.f, 0.f, g, 0.f)
#define QHI_REST_R(g) QHI_H(true, .30f, -.35f, -.40f, 0.f, 0.f, g, 0.f)
#define QHI_OFF Hand{false, {0.f, 0.f, 0.f}, 0.f, 0.f, 0.f, 0.f, 0.f}

// Items 1 / 4: the LEFT hand draws the SMG at the left hip, holds it in front (the right hand far right, open), puts
// it back. Expected (RDR1 VrHolsters.h:11-12): the hold is the left hand, the weapon is placed at the LEFT controller.
inline const Key kDrawLeft[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f), QHI_REST_R(0.f)}, {}},
    {1000, false, "squeeze", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f), QHI_REST_R(0.f)}, {}},
    {2200, true, "", {QHI_H(true, -.25f, -.28f, -.45f, 0.f, 0.f, 1.f, 0.f), QHI_H(true, .45f, -.40f, -.25f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {2400, false, "held", {QHI_H(true, -.25f, -.28f, -.45f, 0.f, 0.f, 1.f, 0.f), QHI_H(true, .45f, -.40f, -.25f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {5400, true, "putaway", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f), QHI_H(true, .45f, -.40f, -.25f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {6400, false, "", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f), QHI_H(true, .45f, -.40f, -.25f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {7400, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// Item 4 "left-only": the same draw with the right controller not tracked (asleep / out of view).
inline const Key kDrawLeftOnly[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_OFF}, {}},
    {600, true, "reach", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f), QHI_OFF}, {}},
    {1000, false, "squeeze", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f), QHI_OFF}, {}},
    {2200, true, "", {QHI_H(true, -.25f, -.28f, -.45f, 0.f, 0.f, 1.f, 0.f), QHI_OFF}, {}},
    {2400, false, "held", {QHI_H(true, -.25f, -.28f, -.45f, 0.f, 0.f, 1.f, 0.f), QHI_OFF}, {}},
    {5400, true, "putaway", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f), QHI_OFF}, {}},
    {6400, false, "", {QHI_H(true, -.22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f), QHI_OFF}, {}},
    {7400, true, "end", {QHI_REST_L(0.f), QHI_OFF}, {}},
};
// Item 2 (+ item 5 with the stick): the RIGHT hand draws the AK at the right shoulder and holds it low across the body
// aimed 35 deg left (hip fire); the LEFT hand closes on the barrel 0.30 m ahead of the right grip - a point that is also
// inside the MELEE belt zone (the bat): RDR1 rule "a free hand at the held long gun's foregrip = the two-hand grip,
// never a draw". R0 = (.15, -.45, -.10), barrel (-sin 35, 0, -cos 35) -> F = R0 + .30 b = (-.022, -.45, -.346).
#define QHI_R_AIM2H(g) QHI_H(true, .15f, -.45f, -.10f, 35.f, 0.f, g, 0.f)
#define QHI_L_FORE(g) QHI_H(true, -.022f, -.45f, -.346f, 35.f, 0.f, g, 0.f)
inline const Key kTwoHand[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {2600, false, "aim", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3400, true, "support_reach", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3800, false, "support", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {}},
    {6800, false, "support_off", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {7600, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {8600, false, "", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {9600, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// Item 5: as kTwoHand, then with the support held: walk back 1.5 s, stop, walk forward 2.5 s, stop (the left stick).
inline const Key kWalkTwoHand[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {2600, false, "aim", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3400, true, "support_reach", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3800, false, "support", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {}},
    {5000, false, "walk_back", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {0.f, -1.f}},
    {6500, false, "stop1", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {0.f, 0.f}},
    {7300, false, "walk_fwd", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {0.f, 1.f}},
    {9800, false, "stop2", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {0.f, 0.f}},
    {11000, false, "support_off", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {11800, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {12800, false, "", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {13800, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// Item 3: the RIGHT hand draws the pistol, tosses it to the left (0.35 m in 120 ms = ~2.9 m/s, the grip opens at 90 ms,
// still moving); the LEFT hand waits open on the path and closes 150 ms after the release (RDR1 catch radius .35).
// Then a slow DROP of the pistol from the left hand (it falls and lies) and the right hand picks it up from the ground.
// The pickup point: where it lay on device (c17j geo probe: body frame x +.14..+.26, z -.44..-.39, the right hand's
// ground radius .35 was missed by .07 with the old point x -.15 z -.50); y -1.45: the AK's grip lay 1.91 m under the
// head (c17k, dy .61 > groundHeight .60 from y -1.30); the AK lay at x +.34 z -.23 (its own point in kTossLong).
inline const Key kToss[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {2600, false, "held_right", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {3800, false, "toss", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {3890, true, "", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, -.06f, -.17f, -.50f, 20.f, 10.f, 0.f, 0.f)}, {}},
    {3920, true, "", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, -.15f, -.15f, -.50f, 25.f, 10.f, 0.f, 0.f)}, {}},
    {4040, false, "catch", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f), QHI_H(true, .30f, -.35f, -.40f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {6000, false, "held_left", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f), QHI_REST_R(0.f)}, {}},
    {8000, false, "drop", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_REST_R(0.f)}, {}},
    {10500, true, "pickup_reach", {QHI_REST_L(0.f), QHI_H(true, .20f, -1.45f, -.42f, 0.f, -60.f, 0.f, 0.f)}, {}},
    {11000, false, "pickup", {QHI_REST_L(0.f), QHI_H(true, .20f, -1.45f, -.42f, 0.f, -60.f, 1.f, 0.f)}, {}},
    {12500, true, "picked", {QHI_REST_L(0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {14500, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f)}, {}},
    {15500, false, "", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f)}, {}},
    {16500, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// Item 3 with a long gun (vr_throw_all 1): the RIGHT hand draws the AK at the right shoulder and holds it in front,
// tosses it to the left (as kToss), the LEFT hand catches, drops it, the RIGHT hand picks it up from the ground and
// puts it back at the shoulder (release in the holster core = the explicit holstering).
inline const Key kTossLong[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {2600, false, "held_right", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {3800, false, "toss", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {3890, true, "", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, -.06f, -.17f, -.50f, 20.f, 10.f, 0.f, 0.f)}, {}},
    {3920, true, "", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, -.15f, -.15f, -.50f, 25.f, 10.f, 0.f, 0.f)}, {}},
    {4040, false, "catch", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f), QHI_H(true, .30f, -.35f, -.40f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {6000, false, "held_left", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f), QHI_REST_R(0.f)}, {}},
    {8000, false, "drop", {QHI_H(true, -.15f, -.20f, -.50f, 0.f, 0.f, 0.f, 0.f), QHI_REST_R(0.f)}, {}},
    {10500, true, "pickup_reach", {QHI_REST_L(0.f), QHI_H(true, .30f, -1.45f, -.28f, 0.f, -60.f, 0.f, 0.f)}, {}},
    {11000, false, "pickup", {QHI_REST_L(0.f), QHI_H(true, .30f, -1.45f, -.28f, 0.f, -60.f, 1.f, 0.f)}, {}},
    {12500, true, "picked", {QHI_REST_L(0.f), QHI_H(true, .20f, -.25f, -.45f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {14500, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {15500, false, "", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {16500, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// Item 3, two hands: the AK in both hands (two_hand's grip), the RIGHT hand lets go - the AK stays in the LEFT hand (a
// handoff, no throw); then the LEFT lets go slowly - the last hand: it drops and lies.
inline const Key kTwoHandRelease[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {2600, false, "aim", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3400, true, "support_reach", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3800, false, "support", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {}},
    {5000, false, "right_off", {QHI_L_FORE(1.f), QHI_R_AIM2H(0.f)}, {}},
    {5600, true, "held_left", {QHI_L_FORE(1.f), QHI_REST_R(0.f)}, {}},
    {7600, false, "left_off", {QHI_L_FORE(0.f), QHI_REST_R(0.f)}, {}},
    {10000, false, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// Item 6: the RIGHT hand draws the pistol, aims forward at arm's length (shot), brings it up to the eye (0.12 m in front
// of the right eye, the sights at the eye) and holds it there (shot), back out (shot). Expected: the aim keeps working.
inline const Key kFace[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {2600, false, "far", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {4000, false, "", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 1.f)}, {}},
    {4200, false, "", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {5700, true, "near", {QHI_REST_L(0.f), QHI_H(true, .04f, -.06f, -.14f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {7500, false, "", {QHI_REST_L(0.f), QHI_H(true, .04f, -.06f, -.14f, 0.f, 0.f, 1.f, 1.f)}, {}},
    {7700, false, "", {QHI_REST_L(0.f), QHI_H(true, .04f, -.06f, -.14f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {9700, true, "far2", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {10700, false, "", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 1.f)}, {}},
    {10900, false, "", {QHI_REST_L(0.f), QHI_H(true, .15f, -.20f, -.50f, 0.f, 0.f, 1.f, 0.f)}, {}},
    {11900, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 1.f, 0.f)}, {}},
    {12900, false, "", {QHI_REST_L(0.f), QHI_H(true, .22f, -.58f, -.05f, 0.f, -60.f, 0.f, 0.f)}, {}},
    {13900, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// SWIM STROKES (quest/vr/gta4_vr_swim.cpp): eight strokes with both hands, 0.5 m back in 0.6 s and forward again in 0.6
// s, then still hands for 4 s (the glide must end).
#define QHI_SWIM(z) QHI_H(true, -.25f, -.30f, z, 0.f, 0.f, 0.f, 0.f)
#define QHI_SWIM_R(z) QHI_H(true, .25f, -.30f, z, 0.f, 0.f, 0.f, 0.f)
inline const Key kSwim[] = {
    {0, false, "rest", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {1000, false, "strokes", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {1600, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {2200, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {2800, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {3400, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {4000, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {4600, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {5200, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {5800, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {6400, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {7000, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {7600, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {8200, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {8800, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {9400, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {10000, true, "", {QHI_SWIM(-.15f), QHI_SWIM_R(-.15f)}, {}},
    {10600, true, "", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {10700, false, "glide", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
    {14700, false, "end", {QHI_SWIM(-.65f), QHI_SWIM_R(-.65f)}, {}},
};
// DIVING (quest/vr/gta4_vr_dive_logic.h): still hands for 12 s (he sinks, 0.22 m/s), sculling sideways for 12 s (he
// comes up; the head must look level: a downward gaze takes the lift away), still again for 4 s.
inline const Key kSink[] = {
    {0, false, "still", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {12000, false, "scull", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {12300, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {12600, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {12900, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {13200, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {13500, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {13800, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {14100, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {14400, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {14700, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {15000, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {15300, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {15600, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {15900, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {16200, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {16500, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {16800, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {17100, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {17400, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {17700, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {18000, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {18300, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {18600, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {18900, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {19200, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {19500, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {19800, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {20100, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {20400, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {20700, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {21000, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {21300, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {21600, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {21900, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {22200, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {22500, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {22800, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {23100, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {23400, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {23700, true, "", {QHI_H(true, -.55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f), QHI_H(true, .55f, -.30f, -.45f, 0.f, 0.f, 0.f, 0.f)}, {}},
    {24000, true, "", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {24050, false, "still2", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
    {28050, false, "end", {QHI_SWIM(-.45f), QHI_SWIM_R(-.45f)}, {}},
};
// CLIMB BY HAND (quest/vr/gta4_vr_climb.cpp). "pickup_*": the right hand goes where the climbing code publishes the
// edge / the ladder in front of the body (HandInjectSeek). "ledge": in the water or on foot, facing the edge: open hand
// there, squeeze, pull down.
inline const Key kLedge[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {1500, false, "pickup_edge", {QHI_REST_L(0.f), QHI_H(true, 0.15f, -0.10f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {4000, false, "pickup_hold", {QHI_REST_L(0.f), QHI_H(true, 0.15f, -0.10f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {6000, false, "pull", {QHI_REST_L(0.f), QHI_H(true, 0.15f, -0.75f, -0.45f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {7000, false, "climb", {QHI_REST_L(0.f), QHI_H(true, 0.15f, -0.75f, -0.45f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {11000, false, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// "ladder": facing a ladder end: squeeze it, 6 s for the game's get-on, eight pulls hand over hand (up to 4 m up), both hands
// off for 4 s (he must stay), ten pushes down.
inline const Key kLadder[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {1500, false, "pickup_rung", {QHI_REST_L(0.f), QHI_H(true, 0.15f, -0.10f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {4000, false, "pickup_grab", {QHI_REST_L(0.f), QHI_H(true, 0.15f, -0.10f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {6000, false, "get_on", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {12000, false, "up", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {12700, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {12800, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {12900, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {13200, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {13900, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {14000, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {14100, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {14400, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {15100, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {15200, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {15300, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {15600, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {16300, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {16400, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {16500, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {16800, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {17500, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {17600, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {17700, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {18000, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {18700, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {18800, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {18900, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {19200, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {19900, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {20000, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {20100, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {20400, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {21100, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {21200, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {21300, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {21600, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {21700, false, "hands_off", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {25700, false, "down", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {26400, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {26500, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {26600, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {26900, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {27600, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {27700, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {27800, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {28100, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {28800, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {28900, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {29000, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {29300, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {30000, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {30100, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {30200, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {30500, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {31200, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {31300, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {31400, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {31700, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {32400, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {32500, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {32600, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {32900, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {33600, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {33700, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {33800, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {34100, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {34800, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {34900, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {35000, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {35300, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {36000, true, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {36100, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {36200, false, "", {QHI_H(true, -0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {36500, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {37200, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {37300, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 1.f, 0.f)}, {}},
    {37400, false, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, 0.05f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {37700, true, "", {QHI_H(true, -0.15f, -0.45f, -0.40f, 0.f, 20.f, 1.f, 0.f), QHI_H(true, 0.15f, -0.45f, -0.40f, 0.f, 20.f, 0.f, 0.f)}, {}},
    {39700, false, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
#undef QHI_SWIM
#undef QHI_SWIM_R
// A long gun brought to the face: the AK from the back (BACK LAST: the last long gun / the rifle first), both hands
// (two_hand's grip), then brought to the face like a player does - the right grip at the cheek (the scope's eye spot),
// the wrist bent UP (pitch 30, then 55: the controller's forward away from the line to the support hand = the two-hand
// bend), the left hand on the fore-end 0.38 m ahead; a shot in each. 'near' and 'near_bent' last > 7 s, so one 5 s
// GTA4Arm window lies wholly inside each.
#define QHI_R_CHEEK(pt, g, tr) QHI_H(true, .06f, -.16f, -.12f, 0.f, pt, g, tr)
#define QHI_L_CHEEKFORE(g) QHI_H(true, .00f, -.18f, -.50f, 0.f, 0.f, g, 0.f)
inline const Key kFaceAk[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2200, true, "", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {2600, false, "aim", {QHI_REST_L(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3400, true, "support_reach", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {3800, false, "support", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {}},
    {5000, false, "", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {}},
    {6200, true, "near", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(30.f, 1.f, 0.f)}, {}},
    {11000, false, "", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(30.f, 1.f, 1.f)}, {}},
    {11200, false, "", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(30.f, 1.f, 0.f)}, {}},
    {13200, false, "", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(30.f, 1.f, 0.f)}, {}},
    {13800, true, "near_bent", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(55.f, 1.f, 0.f)}, {}},
    {18000, false, "", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(55.f, 1.f, 1.f)}, {}},
    {18200, false, "", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(55.f, 1.f, 0.f)}, {}},
    {20800, false, "", {QHI_L_CHEEKFORE(1.f), QHI_R_CHEEK(55.f, 1.f, 0.f)}, {}},
    {22000, true, "far2", {QHI_L_FORE(1.f), QHI_R_AIM2H(1.f)}, {}},
    {23000, false, "support_off", {QHI_L_FORE(0.f), QHI_R_AIM2H(1.f)}, {}},
    {24000, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {25000, false, "", {QHI_REST_L(0.f), QHI_H(true, .20f, -.15f, .15f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {26000, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
#undef QHI_L_CHEEKFORE
#undef QHI_R_CHEEK
// CAR DOORS (gta4_vr_hands.cpp DoorScript): the right hand goes to the real handle of the nearest front door, squeezes,
// pulls it open, waits (a still hand must keep the door), opens the hand, pushes the leaf shut from outside. In the
// "door_*" phases the right grip sits where libmain publishes it (HandInjectRightLocal, < 300 ms ago; else the key);
// the player must stand beside a car (debug.gta4.vr_hcar_test place).
inline const Key kDoor[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {1500, false, "door_reach", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {3200, false, "door_squeeze", {QHI_REST_L(0.f), QHI_REST_R(1.f)}, {}},
    {3900, false, "door_pull", {QHI_REST_L(0.f), QHI_REST_R(1.f)}, {}},
    {5900, false, "door_wait", {QHI_REST_L(0.f), QHI_REST_R(1.f)}, {}},
    {8900, false, "door_open", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {9900, false, "door_push", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {12500, false, "door_back", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {13500, false, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// A still pose (both hands at rest, open): the baseline capture.
inline const Key kRest[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {3000, false, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// vr-scope (vrc19_check.sh): the RIGHT hand draws the sniper rifle from the SNIPER socket (behind the head, high:
// (0, .08, .14)), shoulders it at arm's length (eye 30 cm behind the eyepiece: the lens, no FULL ZOOM), the LEFT hand
// takes the fore-end 0.30 m ahead (two-hand support), then both bring it to the eye: the right grip 10 cm in front of
// and 8 cm under the right eye (x = +.032, the eye of debug.gta4.vr_eye_center 1) - with the SCOPE defaults (FORWARD
// -2 cm, UP 8 cm) the eyepiece is 8 cm in front of the right eye on its axis (FULL ZOOM, DIST 12 cm). "eye" is held 50 s
// (changes the zoom / FULL ZOOM / vr_scope props and dumps meanwhile), then two shots, the rifle lowered (aimed down,
// disengaged view), the support off, put away.
// SCOPE2: the grip 16 cm below, 2 cm right of and 5.5 cm farther than the eyepiece (xr_scope_logic.h Tuning defaults), so
// the lens is 28 cm (shoulder) / 8 cm (eye) in front of the right eye; the support hand 30 cm ahead of the grip.
#define QHI_R_SHOULDER(g, tr) QHI_H(true, .052f, -.16f, -.335f, 0.f, 0.f, g, tr)
#define QHI_L_SHOULDER(g) QHI_H(true, .052f, -.16f, -.635f, 0.f, 0.f, g, 0.f)
#define QHI_R_EYE(g, tr) QHI_H(true, .052f, -.16f, -.135f, 0.f, 0.f, g, tr)
#define QHI_L_EYE(g) QHI_H(true, .052f, -.16f, -.435f, 0.f, 0.f, g, 0.f)
#define QHI_L_EYE_LT(g, tr) QHI_H(true, .052f, -.16f, -.435f, 0.f, 0.f, g, tr)
inline const Key kScope[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2400, true, "", {QHI_REST_L(0.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {2600, false, "shoulder", {QHI_REST_L(0.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {3400, true, "support_reach", {QHI_L_SHOULDER(0.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {3800, false, "lens", {QHI_L_SHOULDER(1.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {6800, false, "", {QHI_L_SHOULDER(1.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {7800, true, "", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {8000, false, "eye", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {58000, false, "fire", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 1.f)}, {}},
    {58300, false, "", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {60000, false, "", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 1.f)}, {}},
    {60300, false, "", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {62500, true, "lowered", {QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 1.f, 0.f), QHI_H(true, .10f, -.62f, -.68f, 0.f, -40.f, 1.f, 0.f)}, {}},
    {67500, false, "support_off", {QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 0.f, 0.f), QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 1.f, 0.f)}, {}},
    {68000, false, "", {QHI_REST_L(0.f), QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 1.f, 0.f)}, {}},
    {69500, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {70500, false, "", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {71500, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// vr-scope LT (vrc19_check.sh S7): kScope's draw / shoulder / support / eye, then the LEFT trigger (= the pad's LT, the
// game's aim: its stock full-screen sniper zoom) held on the active lens for 16 s ("lt_scope": the scope must withhold
// it - "lt withheld" grows, the game's aim task t6 stays 0), released, and held again 16 s ("lt_native": the earlier
// version sets debug.gta4.vr_scope_native 1 = the stock scope kept, the control that the t6 detector sees the stock
// aim). 16 s = at least two whole 5 s log windows inside each phase at any alignment. No shots (RT 0).
inline const Key kScopeLt[] = {
    {0, false, "rest", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
    {600, true, "reach", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {1000, false, "draw", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {2400, true, "", {QHI_REST_L(0.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {2600, false, "shoulder", {QHI_REST_L(0.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {3400, true, "support_reach", {QHI_L_SHOULDER(0.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {3800, false, "lens", {QHI_L_SHOULDER(1.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {6800, false, "", {QHI_L_SHOULDER(1.f), QHI_R_SHOULDER(1.f, 0.f)}, {}},
    {7800, true, "", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {8000, false, "eye", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {10000, false, "lt_scope", {QHI_L_EYE_LT(1.f, 1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {26000, false, "lt_gap", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {29000, false, "lt_native", {QHI_L_EYE_LT(1.f, 1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {45000, false, "lt_off", {QHI_L_EYE(1.f), QHI_R_EYE(1.f, 0.f)}, {}},
    {47000, true, "lowered", {QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 1.f, 0.f), QHI_H(true, .10f, -.62f, -.68f, 0.f, -40.f, 1.f, 0.f)}, {}},
    {52000, false, "support_off", {QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 0.f, 0.f), QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 1.f, 0.f)}, {}},
    {52500, false, "", {QHI_REST_L(0.f), QHI_H(true, .10f, -.40f, -.45f, 0.f, -40.f, 1.f, 0.f)}, {}},
    {54000, true, "putaway", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 1.f, 0.f)}, {}},
    {55000, false, "", {QHI_REST_L(0.f), QHI_H(true, .00f, .08f, .14f, 0.f, 60.f, 0.f, 0.f)}, {}},
    {56000, true, "end", {QHI_REST_L(0.f), QHI_REST_R(0.f)}, {}},
};
// PHONE IN THE HAND IN A VEHICLE: the right hand holds it in front of the face, 12 s still, then moves with the grip squeezed
// (it must not grab the wheel). Loop it by setting another name in between.
inline const Key kCarPhone[] = {
    {0, false, "still", {QHI_REST_L(0.f), QHI_H(true, .12f, -.20f, -.40f, 0.f, -20.f, 0.f, 0.f)}, {}},
    {12000, true, "move", {QHI_REST_L(0.f), QHI_H(true, .12f, -.20f, -.40f, 0.f, -20.f, 1.f, 0.f)}, {}},
    {18000, true, "", {QHI_REST_L(0.f), QHI_H(true, -.05f, -.15f, -.36f, 25.f, -10.f, 1.f, 0.f)}, {}},
    {24000, false, "end", {QHI_REST_L(0.f), QHI_H(true, .12f, -.20f, -.40f, 0.f, -20.f, 0.f, 0.f)}, {}},
};
#undef QHI_L_EYE_LT
#undef QHI_L_EYE
#undef QHI_R_EYE
#undef QHI_L_SHOULDER
#undef QHI_R_SHOULDER
#undef QHI_L_FORE
#undef QHI_R_AIM2H
#undef QHI_OFF
#undef QHI_REST_R
#undef QHI_REST_L
#undef QHI_H

template <size_t N>
constexpr Script Make(const char* name, const Key (&k)[N]) {
  return Script{name, k, int(N)};
}
inline const std::array<Script, 18>& Scripts() {
  static const std::array<Script, 18> s{{Make("rest", kRest), Make("draw_left", kDrawLeft), Make("draw_left_only", kDrawLeftOnly),
                                         Make("two_hand", kTwoHand), Make("walk_2h", kWalkTwoHand), Make("toss", kToss),
                                         Make("face", kFace), Make("toss_long", kTossLong),
                                         Make("two_hand_release", kTwoHandRelease), Make("scope", kScope),
                                         Make("scope_lt", kScopeLt), Make("face_ak", kFaceAk), Make("swim", kSwim),
                                         Make("sink", kSink), Make("ledge", kLedge), Make("ladder", kLadder), Make("door", kDoor),
                                         Make("car_phone", kCarPhone)}};
  return s;
}
// The script of a prop value ("" / "off" / unknown = -1).
inline int Find(const char* name) {
  if (!name || !name[0]) return -1;
  const auto& s = Scripts();
  for (int i = 0; i < int(s.size()); ++i)
    if (std::strcmp(s[size_t(i)].name, name) == 0) return i;
  return -1;
}

}  // namespace quest_hand_inject

#ifndef QUEST_XR_EXPORT
#if defined(__GNUC__) || defined(__clang__)
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#else
#define QUEST_XR_EXPORT
#endif
#endif
namespace quest_xr {
// (libquest_xr, quest_xr.cpp): libmain's holsters probe publishes where the resting thrown / dropped weapon's grip
// point is, in the script's body frame (right, up, -forward; quest_hand_inject ToLocal); a running script's "pickup*"
// phases move the right hand there.
QUEST_XR_EXPORT void HandInjectSeek(float x, float y, float z);
// CAR DOORS: the right grip's position in OpenXR LOCAL for a running script's "door*" phases.
QUEST_XR_EXPORT void HandInjectRightLocal(float x, float y, float z);
}  // namespace quest_xr
