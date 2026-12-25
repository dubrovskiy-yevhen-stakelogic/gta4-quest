// HCAR: hands vs cars (and peds) like RDR1 - the pure logic (no engine, no threads; host test
// quest/vr/tests/vr_hands_car_tests.cpp). RDR1's empty hand is a velocity-driven rigid body in the engine's physics
// (VrHandPhys.h:1-2); its visible hand stops where that body stopped (hook A, the "visual stop",
// VrHandPhysMath.h:639-664). GTA IV has no hand body: the stop is geometric here -
//  - the car = two convex pieces from the GET_MODEL_DIMENSIONS box (the lower body up to the belt line and the cabin with
//    slanted windscreen / rear-glass faces); the hand's probes (RDR1 pushOut: palm 3.5 cm, open fingers 9 cm ahead r 3 cm,
//    fist 4 cm + 1.7 cm r 3.5 cm, skin 5 mm, two passes, VrHandPhysMath.h:2001-2042) are pushed out of each piece through
//    the face they entered by (the clip plane on the side of `from`, as pushOut's tangent plane), the side bands of an open
//    door / broken window let the hand in;
//  - peds: RDR1 pushOut VERBATIM on the bone capsules the hands module already builds (RDR1 NPC virtual body);
//  - the drawn wrist target moves by RDR1 visualPlane VERBATIM (lift 6 mm, leash 40 cm, 30 ms tau; RDR1 Levers :63-64);
//  - a push into a car: RDR1's hand body is 2 kg, driven at most 1.5 m/s into a dynamic surface (Levers :61-62) and set 2
//    substeps x 30 fps = 60 times a second: the impulse it hands the car per second is 2 kg x approach x 60 (at most 180 N),
//    here APPLY_FORCE_TO_CAR at the contact point;
//  - car doors: a grip closing at a door handle (or at the leaf / edge of an open door) holds the door, the door angle
//    follows the hand about the hinge (RDR1 DOOR SWING / leaf follow: angular rate cap 6 rad/s; VrHandPhysMath.h:70-82), a
//    released door swings on / latches at latchRatio, the drawn hand stays where it grabbed (RDR1 grab visual, grabVisualM
//    25 cm :2253); any hand pushes the leaf of an open door both ways, closing it latches; a locked parked car (lock 7)
//    opens after a real pull (forcePullM) with the game's alarm chance;
//  - windscreen / rear glass: the tip crossing the cabin's slanted front / rear face inward at glassMps (RDR1 GLASS) -> the
//    engine's own window smash with component 28 / 29 (sub_82595D10 handles both, see gta4_vr_hands.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "gta4_vr_hands_car_rdr1.h"

namespace gta4_vr_hcar {

namespace hp = rdrhp;
using hp::Rows;
using hp::V3;
namespace v = hp::v;

// ============================================== levers ==============================================
struct Levers {
  // Car shape (ours, fractions of the model box: GTA IV gives only the box). sideInset: the lower body's sides inside the
  // box sides (the box holds the mirrors); belt: the lower body top / the cabin bottom (= the hands module's glassBelt .55,
  // where the side glass starts); cabInset: the cabin sides (= glassInset .10, the pane plane); cabFront / cabRear*: the
  // windscreen / rear glass from the box front / back at the belt (Bot, = the glass band .25 / .22) and at the roof (Top).
  float sideInset = .04f, belt = .55f, cabInset = .10f, topInset = .02f;
  float cabFrontBot = .25f, cabFrontTop = .42f, cabRearBot = .22f, cabRearTop = .32f;
  // RDR1 Levers (VrHandPhysMath.h:63-64): leashM .40, visualMs 30, liftM .006.
  float leashM = .40f, visualMs = 30.f, liftM = .006f;
  // RDR1 pushOut (VrHandPhysMath.h:2009-2012): the moves of the hand body further than this from its target since the
  // last tick are a jump (an eye jump / teleport: RDR1 originJumpM); then `from` = the chest.
  float fromMaxM = .8f;
  // Push (RDR1 Levers :61-62 massKg 2, creepMps .10, pushSpeedMps 1.5; 2 substeps x 30 fps = 60 velocity sets per s).
  float handKg = 2.f, creepMps = .10f, pushMps = 1.5f, setsPerSec = 60.f, maxMps = 6.f;
  float pushDepthM = .01f;  // RDR1 pushFirmM 1 cm (:133): a touch shallower than this does not push
  // Doors (ours: fractions of the box length from the front, GTA IV gives no hinge): the front door's hinge and length
  // (two-door cars: the longer front door), the rear door's hinge and length; the handle handleBack before the trailing
  // edge, handleDrop under the belt line; a grab within handleR of it. RDR1 DOOR SWING: doorRateRadS 6 (:71), doorShutDeg 2
  // (:82); the full open angle doorMaxDeg (ours). Grip hysteresis (ours: the grab is a deliberate squeeze).
  float frontHinge = .30f, frontLen = .23f, frontLen2 = .29f, rearHinge = .54f, rearLen = .19f;
  float handleBack = .12f, handleDrop = .06f, handleR = .20f, releaseM = .45f;
  float doorMaxDeg = 70.f, doorRateRadS = 6.f, doorShutDeg = 2.f, gripOn = .70f, gripOff = .35f;
  float doorOpenRatio = .10f;  // a door this far open opens its side band (the hand may reach in)
  float grabVisualM = .25f;    // RDR1 grabVisualM (VrHandPhysMath.h:2253)
  // Doors by hand (ours, start values: not measured on a headset). latchRatio: the engine's own latch band
  // (sub_82459620: ratio <= .05); reachM: a hand this near the leaf may grab it (closed: its rear half within reachZ of
  // the handle height; open: any part); forcePullM: the outward pull that forces a locked parked car; pushR: the hand's
  // half thickness against the leaf, pushMaxM: deeper than this = the leaf jumped, not a push; doorCarM: doors only for
  // a car this near a hand; doorCarMps: a car moving faster is left alone.
  float latchRatio = .05f, reachM = .12f, reachZ = .12f, forcePullM = .10f;
  float pushR = .07f, pushMaxM = .25f, doorCarM = 1.5f, doorCarMps = 1.f;
};

// ============================================== small helpers ==============================================
inline bool Fin(float x) { return std::isfinite(x); }
inline V3 Add(V3 a, V3 b) { return v::add(a, b); }
inline V3 Sub(V3 a, V3 b) { return v::sub(a, b); }
inline V3 Mul(V3 a, float s) { return v::mul(a, s); }
inline float Dot(V3 a, V3 b) { return v::dot(a, b); }

// An entity frame (rows right / forward / up, position; Z-up world).
struct Frame {
  V3 r{1, 0, 0}, f{0, 1, 0}, u{0, 0, 1}, p{0, 0, 0};
  bool ok = false;
};
inline V3 ToLocal(const Frame& m, V3 w) {
  const V3 d = Sub(w, m.p);
  return {Dot(d, m.r), Dot(d, m.f), Dot(d, m.u)};
}
inline V3 DirToLocal(const Frame& m, V3 w) { return {Dot(w, m.r), Dot(w, m.f), Dot(w, m.u)}; }
inline V3 DirToWorld(const Frame& m, V3 l) { return Add(Add(Mul(m.r, l[0]), Mul(m.f, l[1])), Mul(m.u, l[2])); }
inline V3 ToWorld(const Frame& m, V3 l) { return Add(m.p, DirToWorld(m, l)); }
// The rows are a rotation (a car matrix read on another thread can be torn / reused): unit and orthogonal within 2 %.
inline bool Orthonormal(const Frame& m) {
  const auto unit = [](V3 a) { return std::fabs(v::length(a) - 1.f) < .02f; };
  return v::finite(m.r) && v::finite(m.f) && v::finite(m.u) && v::finite(m.p) && unit(m.r) && unit(m.f) && unit(m.u) &&
         std::fabs(Dot(m.r, m.f)) < .02f && std::fabs(Dot(m.r, m.u)) < .02f && std::fabs(Dot(m.f, m.u)) < .02f;
}

// A vehicle's model box (GET_MODEL_DIMENSIONS min / max in the model frame: x right, y forward, z up). The same limits as
// the hands module's Box::Valid (gta4_vr_hands_logic.h).
struct Box {
  V3 mn{}, mx{};
  bool Valid() const {
    return v::finite(mn) && v::finite(mx) && mx[0] - mn[0] > .3f && mx[1] - mn[1] > .3f && mx[2] - mn[2] > .3f &&
           mx[0] - mn[0] < 8.f && mx[1] - mn[1] < 30.f && mx[2] - mn[2] < 8.f;
  }
};

// ============================================== the car hull ==============================================
// A convex piece: n . p <= d inside (n outward, unit). Faces 0 / 1 are the right (+x) / left (-x) sides, 2 / 3 the front /
// back (the cabin's slanted windscreen / rear glass), 4 / 5 the top / bottom.
struct Plane {
  V3 n{};
  float d = 0;
};
enum Face : int { kFaceRight = 0, kFaceLeft, kFaceFront, kFaceBack, kFaceTop, kFaceBottom, kFaceCount };
struct Piece {
  std::array<Plane, kFaceCount> p{};
  bool ok = false;
};
enum PieceId : int { kLower = 0, kCabin = 1, kPieceCount };
struct Hull {
  std::array<Piece, kPieceCount> piece{};
  float beltZ = 0, topZ = 0;
  bool ok = false;
};
inline Plane PlaneThrough(V3 n, V3 point) { return {n, Dot(n, point)}; }
inline Hull MakeHull(const Box& b, const Levers& l) {
  Hull h{};
  if (!b.Valid()) return h;
  const float len = b.mx[1] - b.mn[1], hgt = b.mx[2] - b.mn[2];
  h.beltZ = b.mn[2] + l.belt * hgt;
  h.topZ = b.mx[2] - l.topInset;
  Piece& lo = h.piece[kLower];
  lo.p[kFaceRight] = {{1, 0, 0}, b.mx[0] - l.sideInset};
  lo.p[kFaceLeft] = {{-1, 0, 0}, -(b.mn[0] + l.sideInset)};
  lo.p[kFaceFront] = {{0, 1, 0}, b.mx[1]};
  lo.p[kFaceBack] = {{0, -1, 0}, -b.mn[1]};
  lo.p[kFaceTop] = {{0, 0, 1}, h.beltZ};
  lo.p[kFaceBottom] = {{0, 0, -1}, -b.mn[2]};
  lo.ok = b.mx[0] - b.mn[0] > 2.f * l.sideInset + .2f;
  Piece& cb = h.piece[kCabin];
  const float yFb = b.mx[1] - l.cabFrontBot * len, yFt = b.mx[1] - l.cabFrontTop * len;
  const float yRb = b.mn[1] + l.cabRearBot * len, yRt = b.mn[1] + l.cabRearTop * len;
  const float dz = h.topZ - h.beltZ;
  cb.p[kFaceRight] = {{1, 0, 0}, b.mx[0] - l.cabInset};
  cb.p[kFaceLeft] = {{-1, 0, 0}, -(b.mn[0] + l.cabInset)};
  // windscreen: through (yFb, belt) and (yFt, top), outward (+y, +z); rear glass through (yRb, belt) and (yRt, top), (-y, +z)
  const V3 nf = v::normalized(V3{0.f, dz, yFb - yFt}), nb = v::normalized(V3{0.f, -dz, yRt - yRb});
  cb.p[kFaceFront] = PlaneThrough(nf, V3{0.f, yFb, h.beltZ});
  cb.p[kFaceBack] = PlaneThrough(nb, V3{0.f, yRb, h.beltZ});
  cb.p[kFaceTop] = {{0, 0, 1}, h.topZ};
  cb.p[kFaceBottom] = {{0, 0, -1}, -h.beltZ};
  cb.ok = dz > .1f && yFt > yRt + .2f && yFb > yFt && yRb < yRt && v::length(nf) > .5f && v::length(nb) > .5f &&
          b.mx[0] - b.mn[0] > 2.f * l.cabInset + .2f;
  h.ok = lo.ok;
  return h;
}

// A sphere probe (centre p, radius r) in a piece grown by r: outside (no hit) when any face has n.p - d >= r. The face
// it is pushed out through: the one the probe's move from `pf` entered last (Cyrus-Beck on the grown piece; RDR1 pushOut
// clips on the side of `from`, so a fast hand whose target lies past the middle stops on its near side); `pf` inside the
// grown piece already = the face of the least depth. depth = how far along n the probe must move to touch the face.
struct ProbeHit {
  bool hit = false;
  int face = -1;
  float depth = 0;
  V3 n{};
};
inline ProbeHit ProbePiece(const Piece& pc, V3 p, V3 pf, float r) {
  ProbeHit h{};
  if (!pc.ok || !v::finite(p)) return h;
  float sMax = -1e30f;
  int kMax = -1;
  for (int i = 0; i < kFaceCount; ++i) {
    const float s = Dot(pc.p[size_t(i)].n, p) - pc.p[size_t(i)].d - r;
    if (!(s < 0.f)) return h;
    if (s > sMax) {
      sMax = s;
      kMax = i;
    }
  }
  int kE = -1;
  float tE = -1.f;
  if (v::finite(pf))
    for (int i = 0; i < kFaceCount; ++i) {
      const float sf = Dot(pc.p[size_t(i)].n, pf) - pc.p[size_t(i)].d - r;
      const float sp = Dot(pc.p[size_t(i)].n, p) - pc.p[size_t(i)].d - r;
      if (!(sf > 0.f)) continue;
      const float t = sf / (sf - sp);
      if (t > tE) {
        tE = t;
        kE = i;
      }
    }
  const int k = kE >= 0 ? kE : kMax;
  h.hit = true;
  h.face = k;
  h.n = pc.p[size_t(k)].n;
  h.depth = -(Dot(h.n, p) - pc.p[size_t(k)].d - r);
  return h;
}
inline bool InsidePiece(const Piece& pc, V3 p, float r) {
  if (!pc.ok || !v::finite(p)) return false;
  for (const auto& q : pc.p)
    if (!(Dot(q.n, p) - q.d - r < 0.f)) return false;
  return true;
}

// ============================================== the side openings ==============================================
// Side bands: 0 front left, 1 front right, 2 rear left, 3 rear right (the SMASH_CAR_WINDOW / door index order). A door
// open past doorOpenRatio opens its band in both pieces; a broken / missing window opens it in the cabin only.
struct DoorGeom {
  V3 hinge{};        // local, at the belt line minus handleDrop
  V3 closed{};       // unit, from the hinge along the closed door toward its trailing edge (-y)
  V3 out{};          // unit, the side's outward normal (+-x)
  float len = 0, handle = 0;  // door length, the handle's distance from the hinge
  float y0 = 0, y1 = 0;       // the band (closed door) along y
  float z0 = 0, z1 = 0;       // the leaf's bottom / top (local z)
  float maxDeg = 70.f;        // the full open angle (ratio 1)
  float skin = 0;             // the outer face this far outside the hinge line
  bool real = false;          // the hinge is the model's bone (else the box estimate)
  bool ok = false;
};
inline DoorGeom DoorAt(const Box& b, int door, bool twoDoor, const Levers& l) {
  DoorGeom g{};
  if (!b.Valid() || door < 0 || door > 3 || (twoDoor && door >= 2)) return g;
  const float len = b.mx[1] - b.mn[1], hgt = b.mx[2] - b.mn[2];
  const bool left = door == 0 || door == 2, front = door < 2;
  const float hingeY = b.mx[1] - (front ? l.frontHinge : l.rearHinge) * len;
  g.len = (front ? (twoDoor ? l.frontLen2 : l.frontLen) : l.rearLen) * len;
  const float x = left ? b.mn[0] + l.sideInset : b.mx[0] - l.sideInset;
  g.hinge = {x, hingeY, b.mn[2] + l.belt * hgt - l.handleDrop};
  g.closed = {0, -1, 0};
  g.out = {left ? -1.f : 1.f, 0, 0};
  g.handle = std::max(g.len - l.handleBack, .05f);
  g.y0 = hingeY - g.len;
  g.y1 = hingeY;
  g.z0 = b.mn[2] + .15f * hgt;
  g.z1 = b.mx[2] - .12f * hgt;
  g.maxDeg = l.doorMaxDeg;
  g.ok = g.len > .3f;
  return g;
}
// The door from the model: the hinge bone (vehicle space) and the engine's open / closed angles over the box estimate. The
// front door of a four-door car ends at the rear door's hinge. A bone off its side, outside the box or far from the
// estimate, an angle span outside 20..110 deg or a length outside .6..1.6 m keeps the estimate's value.
struct DoorBones {
  V3 hinge{};
  bool hingeOk = false;
  float rearHingeY = 0;
  bool rearOk = false;
  float openRad = 0, closedRad = 0;
};
inline DoorGeom DoorFromBones(const Box& b, int door, bool twoDoor, const DoorBones& d, const Levers& l) {
  DoorGeom g = DoorAt(b, door, twoDoor, l);
  if (!g.ok) return g;
  const float deg = std::fabs(d.openRad - d.closedRad) * 180.f / hp::pi;
  if (Fin(deg) && deg >= 20.f && deg <= 110.f) g.maxDeg = deg;
  const float side = g.out[0], mid = .5f * (b.mn[0] + b.mx[0]);
  if (!d.hingeOk || !v::finite(d.hinge) || !(side * (d.hinge[0] - mid) > .15f * (b.mx[0] - b.mn[0])) ||
      !(d.hinge[0] > b.mn[0] - .1f && d.hinge[0] < b.mx[0] + .1f) || !(std::fabs(d.hinge[1] - g.hinge[1]) < .8f))
    return g;
  g.skin = std::clamp(side * (g.hinge[0] - d.hinge[0]), 0.f, .15f);
  g.hinge = {d.hinge[0], d.hinge[1], g.hinge[2]};
  if (door < 2 && !twoDoor && d.rearOk && Fin(d.rearHingeY)) {
    const float len = d.hinge[1] - d.rearHingeY - .02f;
    if (len >= .6f && len <= 1.6f) g.len = len;
  }
  g.handle = std::max(g.len - l.handleBack, .05f);
  g.y0 = g.hinge[1] - g.len;
  g.y1 = g.hinge[1];
  g.real = true;
  return g;
}
inline float RatioRad(const DoorGeom& g, float ratio) { return std::clamp(Fin(ratio) ? ratio : 0.f, 0.f, 1.f) * g.maxDeg * hp::pi / 180.f; }
// The leaf's direction (hinge -> trailing edge) and its normal toward "more open" at the angle a.
inline V3 LeafDir(const DoorGeom& g, float a) { return Add(Mul(g.closed, std::cos(a)), Mul(g.out, std::sin(a))); }
inline V3 LeafNormal(const DoorGeom& g, float a) { return Add(Mul(g.closed, -std::sin(a)), Mul(g.out, std::cos(a))); }
// A point of the leaf's outer face: u along it from the hinge, at height z (local), off = outside the face.
inline V3 LeafPoint(const DoorGeom& g, float a, float u, float z, float off = 0.f) {
  V3 p = Add(Add(g.hinge, Mul(LeafDir(g, a), u)), Mul(LeafNormal(g, a), g.skin + off));
  p[2] = z;
  return p;
}
// The door angle (rad) of a point (local): 0 = along the closed door, > 0 = swung out.
inline float HandAngle(const DoorGeom& g, V3 pLocal) {
  const V3 d = Sub(pLocal, g.hinge);
  return std::atan2(Dot(d, g.out), Dot(d, g.closed));
}
// The handle (local) of the door at open fraction ratio (angle = ratio x its open angle about the vertical hinge).
inline V3 HandleAt(const DoorGeom& g, float ratio) { return LeafPoint(g, RatioRad(g, ratio), g.handle, g.hinge[2]); }
struct Openings {
  std::array<bool, 4> doorOpen{}, windowOpen{};
  bool twoDoor = false;
};
// The side band of a local point: -1 none, else the band index (by side and by the closed door bands).
inline int SideBand(const Box& b, bool twoDoor, V3 p, const Levers& l) {
  const bool left = p[0] < .5f * (b.mn[0] + b.mx[0]);
  for (int door = 0; door < 4; ++door) {
    if ((door == 0 || door == 2) != left) continue;
    const DoorGeom g = DoorAt(b, door, twoDoor, l);
    if (g.ok && p[1] >= g.y0 && p[1] <= g.y1) return door;
  }
  return -1;
}
inline bool BandOpen(const Openings& o, int band, PieceId piece) {
  if (band < 0 || band > 3) return false;
  return o.doorOpen[size_t(band)] || (piece == kCabin && o.windowOpen[size_t(band)]);
}

// ============================================== the hand probes ==============================================
// RDR1 pushOut (VrHandPhysMath.h:2009-2012): the palm centre (r 3.5 cm) and the open fingers (B + F 9 cm, r 3 cm) or the
// fist (B + F 4 cm + N 1.7 cm, r 3.5 cm), skin 5 mm. rows = {S, F, N} (F = the knuckles' direction, N = out of the palm).
// Test the near side of the vehicle, including which row the hand
// passes through. A broken window on the opposite side is insufficient.
inline bool ReachSeat(const Box& b, const Hull& hull, const Openings& o,
                      V3 player, V3 tip, const Levers& l) {
  if (!hull.ok || !hull.piece[kCabin].ok || !v::finite(player) || !v::finite(tip) ||
      tip[2] >= hull.topZ || tip[2] <= b.mn[2]) return false;
  const bool left = player[0] < b.mn[0] + l.cabInset;
  if (!left && player[0] <= b.mx[0] - l.cabInset) return false;
  const float side = left ? b.mn[0] + l.cabInset : b.mx[0] - l.cabInset;
  if (left ? tip[0] < side - .08f : tip[0] > side + .08f) return false;
  const float dx = tip[0] - player[0];
  if (left ? dx <= 0.f : dx >= 0.f) return false;
  V3 p = tip;
  p[0] = side;
  p[1] = player[1] + (tip[1] - player[1]) * std::min(1.f, (side - player[0]) / dx);
  const int band = SideBand(b, o.twoDoor, p, l);
  return BandOpen(o, band, p[2] > hull.beltZ ? kCabin : kLower);
}

struct Probes {
  std::array<V3, 2> off{};
  std::array<float, 2> r{};
};
inline Probes HandProbes(const Rows& rows, bool fist) {
  Probes p{};
  const V3 F = v::normalized(rows[1]), N = v::normalized(rows[2]);
  p.off = {V3{0, 0, 0}, fist ? Add(Mul(F, .04f), Mul(N, .017f)) : Mul(F, .09f)};
  p.r = {.035f + .005f, (fist ? .035f : .03f) + .005f};
  return p;
}
// The GTA IV grip pose -> RDR1 palm rows: F = the knuckles (0, -1, -1)/sqrt2 in the grip frame (gta4_vr_arm_ik.h
// DefaultAimInGrip), N = out of the palm (OpenXR grip +x into the right palm / out of the left one), S = F x N.
inline Rows PalmRows(V3 ax, V3 ay, V3 az, bool right) {
  constexpr float k = .70710678f;
  const V3 F = v::normalized(Add(Mul(ay, -k), Mul(az, -k)));
  const V3 N = v::normalized(right ? Mul(ax, -1.f) : ax);
  return {v::normalized(v::cross(F, N)), F, N};
}

// ============================================== one car: clip a hand ==============================================
// Per hand per car: the piece the hand went into through an opening (it is not clipped by that piece until it leaves it).
struct PassMem {
  std::uintptr_t car = 0;
  std::array<bool, kPieceCount> pass{};
};
struct CarIn {
  std::uintptr_t id = 0;
  Box box{};
  Hull hull{};
  Frame m{};
  Openings open{};
};
struct CarClip {
  bool hit = false;
  int piece = -1, face = -1;
  float depth = 0;  // the deepest probe penetration of the first pass (world metres)
  V3 n{};           // world, out of that face
  unsigned passed = 0;  // probes let through an opening
};
// c: in the target, out clipped (world). from: where the hand was (world). Two passes as RDR1 pushOut.
inline CarClip ClipCar(V3& c, V3 from, const Probes& pr, const CarIn& car, PassMem& pm, const Levers& l) {
  CarClip out{};
  if (!car.hull.ok || !car.m.ok || !v::finite(c)) return out;
  if (pm.car != car.id) pm = PassMem{car.id, {}};
  V3 cl = ToLocal(car.m, c);
  const V3 fl = v::finite(from) ? ToLocal(car.m, from) : cl;
  std::array<V3, 2> offL{};
  for (int k = 0; k < 2; ++k) offL[size_t(k)] = DirToLocal(car.m, pr.off[size_t(k)]);
  // a pass ends when no probe is inside the grown piece any more
  for (int pi = 0; pi < kPieceCount; ++pi) {
    bool inside = false;
    for (int k = 0; k < 2; ++k) inside = inside || InsidePiece(car.hull.piece[size_t(pi)], Add(cl, offL[size_t(k)]), pr.r[size_t(k)]);
    if (!inside) pm.pass[size_t(pi)] = false;
  }
  for (int pass = 0; pass < 2; ++pass)
    for (int pi = 0; pi < kPieceCount; ++pi) {
      const Piece& pc = car.hull.piece[size_t(pi)];
      if (!pc.ok || pm.pass[size_t(pi)]) continue;
      for (int k = 0; k < 2; ++k) {
        const V3 p = Add(cl, offL[size_t(k)]), pf = Add(fl, offL[size_t(k)]);
        const ProbeHit h = ProbePiece(pc, p, pf, pr.r[size_t(k)]);
        if (!h.hit || !(h.depth > 0.f) || !Fin(h.depth)) continue;
        if (h.face == kFaceLeft || h.face == kFaceRight) {
          const int band = SideBand(car.box, car.open.twoDoor, p, l);
          if (BandOpen(car.open, band, PieceId(pi))) {  // in through an open door / a broken window
            pm.pass[size_t(pi)] = true;
            ++out.passed;
            break;
          }
        }
        if (pass == 0 && h.depth > out.depth) {
          out.hit = true;
          out.depth = h.depth;
          out.piece = pi;
          out.face = h.face;
          out.n = DirToWorld(car.m, h.n);
        }
        cl = Add(cl, Mul(h.n, h.depth));
      }
    }
  c = ToWorld(car.m, cl);
  return out;
}

// ============================================== the hand: cars + peds + the visual stop ==============================================
constexpr unsigned kMaxCars = 4;
struct Scene {
  std::array<CarIn, kMaxCars> cars{};
  unsigned nCars = 0;
  hp::VBodies peds{};  // RDR1 NPC virtual body (count 0 = none)
  float pedAgeS = 0;   // the capsules' age (RDR1 pushOut moves them on by vel x min(age, 50 ms))
  bool stopCars = true, stopPeds = true;
};
struct HandMem {
  hp::VisualMem vis{};
  std::array<PassMem, kMaxCars> pass{};
  V3 prevC{};             // last clipped target (world)
  std::uintptr_t prevCar = 0;
  V3 prevLocal{};         // ... in that car's frame (the car moves on under it)
  bool prevOk = false;
};
struct ClipOut {
  V3 offset{};         // add to the wrist / grip target (world)
  float rawDepth = 0;  // |clipped - target| before the visual filter (m)
  float carDepth = 0, pedDepth = 0;
  int car = -1, face = -1, piece = -1;
  int ped = -1;
  bool grab = false;
  unsigned passed = 0;
  V3 n{};
};
// raw: this frame's grip target (world); rows: the palm rows; chest: the body (the fallback `from`); dtS: since the last
// call; grab: the handle the hand holds (world) or nullptr.
inline ClipOut ClipHand(const Scene& s, HandMem& m, V3 raw, const Rows& rows, bool fist, V3 chest, float dtS, const V3* grab,
                        const Levers& l) {
  ClipOut o{};
  if (!v::finite(raw)) {
    m = HandMem{};
    return o;
  }
  if (grab && v::finite(*grab)) {  // RDR1 grabVisual: the drawn hand at the held point, capped, the plane memory cleared
    V3 d = Sub(*grab, raw);
    const float dl = v::length(d);
    if (dl > l.grabVisualM && dl > 0.f) d = Mul(d, l.grabVisualM / dl);
    m.vis = hp::VisualMem{};
    m.prevOk = false;
    o.offset = v::finite(d) ? d : V3{0, 0, 0};
    o.grab = true;
    return o;
  }
  // from: last frame's clipped target, carried with its car; a jump or nothing -> the chest
  V3 from = v::finite(chest) ? chest : raw;
  if (m.prevOk) {
    from = m.prevC;
    if (m.prevCar)
      for (unsigned i = 0; i < s.nCars; ++i)
        if (s.cars[i].id == m.prevCar && s.cars[i].m.ok) from = ToWorld(s.cars[i].m, m.prevLocal);
    if (!(v::length(Sub(from, raw)) <= l.fromMaxM)) from = v::finite(chest) ? chest : raw;
  }
  V3 c = raw;
  const Probes pr = HandProbes(rows, fist);
  if (s.stopCars)
    for (unsigned i = 0; i < s.nCars && i < kMaxCars; ++i) {
      const CarClip cc = ClipCar(c, from, pr, s.cars[i], m.pass[i], l);
      o.passed += cc.passed;
      if (cc.hit && cc.depth > o.carDepth) {
        o.carDepth = cc.depth;
        o.car = int(i);
        o.face = cc.face;
        o.piece = cc.piece;
        o.n = cc.n;
      }
    }
  if (s.stopPeds && s.peds.count) {
    const hp::VirtualHit vh = hp::pushOut(c, from, rows, fist, s.peds, s.pedAgeS, 1.f);
    if (vh.hit) {
      o.pedDepth = vh.depth;
      o.ped = vh.body;
      if (vh.depth > o.carDepth) o.n = vh.n;
    }
  }
  const V3 d = Sub(c, raw);
  o.rawDepth = v::finite(d) ? v::length(d) : 0.f;
  const bool contact = o.rawDepth > 1e-5f;
  const V3 n = contact ? Mul(d, 1.f / o.rawDepth) : V3{0, 0, 0};
  const Rows none{};
  // RDR1 visualPlane: want = plane + lift - n . B_now with plane = n . (the stopped target) = n . raw + depth
  const hp::VisualOut vo = hp::visualPlane(m.vis, contact, n, contact ? Dot(n, raw) + o.rawDepth : 0.f, raw, none, none, dtS,
                                           l.liftM, l.leashM, l.visualMs * 1e-3f, 0.f, false);
  o.offset = v::finite(vo.offset) ? vo.offset : V3{0, 0, 0};
  // memory for the next `from`
  m.prevC = v::finite(c) ? c : raw;
  m.prevCar = o.car >= 0 ? s.cars[size_t(o.car)].id : 0;
  if (m.prevCar) m.prevLocal = ToLocal(s.cars[size_t(o.car)].m, m.prevC);
  m.prevOk = true;
  return o;
}

// ============================================== push ==============================================
// depthM: the raw hand's clip depth into the car (ClipCar on the controller's grip), n: out of the face (world), vRel: the
// grip's velocity minus the car's (world), swingL: the hand's own speed in the tracking space (the locomotion / snap turn
// are not a push: the hands module's GlassStep rule), dtS: this tick. RDR1: the 2 kg hand body is driven into a dynamic
// surface at most pushSpeedMps, 60 times a second: the impulse per tick = 2 kg x min(approach, 1.5) x 60 x dt. The first
// tick of a contact (edge) is the impact of the hand at its own speed (at most maxSpeedMps 6, RDR1 :61): 2 kg x approach.
struct PushPlan {
  bool push = false, edge = false;
  float approach = 0, impulseNs = 0;
};
inline PushPlan PlanPush(float depthM, V3 n, V3 vRel, float swingL, float dtS, bool edge, const Levers& l) {
  PushPlan p{};
  if (!Fin(depthM) || !v::finite(n) || !v::finite(vRel) || !(dtS > 1e-3f) || dtS > .2f) return p;
  const float a = -Dot(vRel, n);
  p.approach = std::min(Fin(a) ? a : 0.f, Fin(swingL) ? std::max(swingL, 0.f) : 0.f);
  if (!(depthM >= l.pushDepthM) || !(p.approach > l.creepMps)) return p;
  p.push = true;
  p.edge = edge;
  p.impulseNs = edge ? l.handKg * std::min(p.approach, l.maxMps)
                     : l.handKg * std::min(p.approach, l.pushMps) * l.setsPerSec * dtS;
  return p;
}

// ============================================== doors ==============================================
// The doors of the one car a hand is near: geometry, the engine's open ratio, latched, present and attached.
struct CarDoors {
  std::array<DoorGeom, 4> g{};
  std::array<float, 4> ratio{};
  std::array<bool, 4> latched{}, ok{};
};
// The distance of a local point outside the box (0 inside).
inline float BoxDist(const Box& b, V3 p) {
  V3 d{};
  for (size_t k = 0; k < 3; ++k) d[k] = std::max({b.mn[k] - p[k], 0.f, p[k] - b.mx[k]});
  return v::length(d);
}
// The leaf a hand may grab: within reachM of the leaf (closed: its rear half around the handle height; open: any part but
// the hinge side), or within handleR of the handle; the nearest one, -1 none. u / z = the held point: the handle when
// within handleR of it, else the nearest point of the leaf.
struct LeafPick {
  int door = -1;
  float dist = 1e9f;
  float u = 0, z = 0;
};
inline LeafPick PickLeaf(const CarDoors& c, V3 grip, const Levers& l) {
  LeafPick p{};
  if (!v::finite(grip)) return p;
  for (int d = 0; d < 4; ++d) {
    const DoorGeom& g = c.g[size_t(d)];
    if (!g.ok || !c.ok[size_t(d)]) continue;
    const float ratio = c.ratio[size_t(d)], a = RatioRad(g, ratio);
    const bool open = ratio > l.latchRatio;
    const V3 q = Sub(grip, g.hinge);
    const float u = std::clamp(Dot(q, LeafDir(g, a)), (open ? .3f : .5f) * g.len, g.len);
    const float z = open ? std::clamp(grip[2], g.z0, g.z1) : std::clamp(grip[2], g.hinge[2] - l.reachZ, g.hinge[2] + l.reachZ);
    const float leaf = v::length(Sub(grip, LeafPoint(g, a, u, z)));
    const float handle = v::length(Sub(grip, HandleAt(g, ratio)));
    const float dist = std::min(leaf, std::max(handle - (l.handleR - l.reachM), 0.f));
    if (!(dist <= l.reachM) || !(dist < p.dist)) continue;
    p = {d, dist, u, z};
    if (handle <= l.handleR) p.u = g.handle, p.z = g.hinge[2];
  }
  return p;
}
// Which hands may touch doors: a tracked hand that holds no weapon (weapon 0 = unarmed; leftHold: the weapon sits in the left).
inline unsigned DoorHands(bool leftOk, bool rightOk, int weapon, bool leftHold) {
  const bool armed = weapon != 0;
  return (leftOk && !(armed && leftHold) ? 1u : 0u) | (rightOk && (!armed || leftHold) ? 2u : 0u);
}
// The squeeze belongs to the door (the holsters ignore it): the hand hovered there open; kept until the hand opens again.
inline bool ClaimStep(bool claimed, bool hover, float grip, const Levers& l) {
  return claimed && grip >= l.gripOff ? true : hover && !(grip >= l.gripOff);
}

// GET_CAR_DOOR_LOCK_STATUS (veh +4784) as the game's enter task treats the player: 0 / 1 open. 7 (parked cars): with that
// door's window broken the game unlocks it (writes 1, alarm chance); intact: a real pull by hand forces it, the same
// effect. 5: unlocked once nobody living drives. Every other value, and a car with a living driver, refuses.
enum LockVerdict : uint8_t { kLockOpen = 0, kLockUnlock, kLockForce, kLockRefuse, kLockVerdictCount };
inline constexpr std::array<const char*, kLockVerdictCount> kLockVerdictNames{"open", "unlocked", "pull to force", "refused"};
inline LockVerdict JudgeLock(int status, bool windowIntact, bool livingDriver) {
  if (livingDriver) return kLockRefuse;
  if (status == 0 || status == 1) return kLockOpen;
  if (status == 7) return windowIntact ? kLockForce : kLockUnlock;
  if (status == 5) return kLockUnlock;
  return kLockRefuse;
}
inline bool LockAlarms(int status) { return status == 7; }

enum DoorEvent : uint8_t { kDoorNone = 0, kDoorGrab, kDoorMove, kDoorRelease, kDoorShut, kDoorLost, kDoorForced, kDoorLet, kDoorEventCount };
inline constexpr std::array<const char*, kDoorEventCount> kDoorEventNames{"none", "grab", "move", "release", "shut", "lost", "forced", "let go"};
struct DoorHold {
  bool on = false;
  std::uintptr_t car = 0;
  int door = -1;
  float ratio = 0, ratio0 = 0, ang0 = 0;
  float u = 0, z = 0;    // the held point of the leaf
  bool locked = false;   // lock 7 not forced yet: the door does not move
  float pull = 0;        // the outward pull so far (m)
  V3 grab0{};            // the hand at the grab (local)
};
struct DoorStep {
  DoorEvent ev = kDoorNone;
  float ratio = 0;
};
// Starts a hold: the grip closed (from below gripOff... to at least gripOn this tick) at a handle.
inline bool GripClosed(float prevGrip, float grip, const Levers& l) { return Fin(grip) && grip >= l.gripOn && !(prevGrip >= l.gripOn); }
inline DoorHold BeginHold(std::uintptr_t car, int door, const DoorGeom& g, float ratioNow, V3 gripLocal, const LeafPick& at, bool locked) {
  DoorHold h{};
  h.on = true;
  h.car = car;
  h.door = door;
  h.ratio = h.ratio0 = std::clamp(Fin(ratioNow) ? ratioNow : 0.f, 0.f, 1.f);
  h.ang0 = HandAngle(g, gripLocal);
  h.u = at.u;
  h.z = at.z;
  h.locked = locked;
  h.grab0 = gripLocal;
  return h;
}
inline V3 HeldAt(const DoorHold& h, const DoorGeom& g) { return LeafPoint(g, RatioRad(g, h.ratio), h.u, h.z); }
// One tick of a held door: the open fraction follows the hand's angle about the hinge (relative to the grab), at most
// doorRateRadS; released (grip under gripOff) or the hand more than releaseM from the held point: a door within latchRatio
// (the target and the engine's own ratio: a blocked door lags) shuts, any other one is left to swing. A locked door stays
// put until the hand has pulled forcePullM away from the car while holding; then it is forced and follows from there.
inline DoorStep HoldTick(DoorHold& h, const DoorGeom& g, V3 gripLocal, float grip, float dtS, float engineRatio, const Levers& l) {
  DoorStep s{};
  if (!h.on) return s;
  s.ratio = h.ratio;
  if (!g.ok || !v::finite(gripLocal)) {
    h = DoorHold{};
    s.ev = kDoorLost;
    return s;
  }
  const float maxRad = g.maxDeg * hp::pi / 180.f;
  const bool far = v::length(Sub(gripLocal, HeldAt(h, g))) > l.releaseM;
  if (!(grip >= l.gripOff) || far) {
    const float at = std::max(h.ratio, Fin(engineRatio) ? engineRatio : 0.f);
    s.ev = h.locked ? kDoorLet : at <= l.latchRatio ? kDoorShut : kDoorRelease;
    s.ratio = s.ev == kDoorShut ? 0.f : h.ratio;
    h = DoorHold{};
    return s;
  }
  if (h.locked) {
    h.pull = Dot(Sub(gripLocal, h.grab0), g.out);
    if (!(h.pull >= l.forcePullM)) return s;
    h.locked = false;
    s.ev = kDoorForced;
    return s;
  }
  const float want = std::clamp(h.ratio0 + (HandAngle(g, gripLocal) - h.ang0) / maxRad, 0.f, 1.f);
  const float stepMax = (dtS > 0.f && Fin(dtS) ? std::min(dtS, .2f) : 0.f) * l.doorRateRadS / maxRad;
  const float next = h.ratio + std::clamp(want - h.ratio, -stepMax, stepMax);
  s.ev = std::fabs(next - h.ratio) > 1e-4f ? kDoorMove : kDoorNone;
  h.ratio = next;
  s.ratio = next;
  return s;
}
// Drive the engine's door this tick? Any drive unlatches it: a latched door only once the hand has it past the latch band.
inline bool DriveNow(bool latched, float want, const Levers& l) { return !latched || want > l.latchRatio; }

// Any hand against the leaf of an OPEN door. The side of the leaf is learnt only while the hand is clear of it (a hand that
// lets the leaf go, or meets its edge, does not push until it was clear); from that side the leaf cannot pass through the
// hand: want = the leaf angle that just touches it, at most doorRateRadS. A hand on the outer side (+1) only closes, between
// the door and the car (-1) only opens; closed to latchRatio = shut. Never a latched door.
struct PushMem {
  std::uintptr_t car = 0;
  int door = -1, side = 0;
};
struct LeafPush {
  bool contact = false, shut = false;
  float want = 0;
};
inline LeafPush PushLeaf(PushMem& m, std::uintptr_t car, int door, const DoorGeom& g, float ratio, bool latched, V3 p, float dtS, const Levers& l) {
  LeafPush o{};
  if (m.car != car || m.door != door) m = {car, door, 0};
  if (!g.ok || !v::finite(p) || !Fin(ratio) || latched || !(ratio > l.latchRatio)) {
    m.side = 0;
    return o;
  }
  const float a = RatioRad(g, ratio), mid = .5f * g.skin;
  const V3 q = Sub(p, g.hinge);
  const float u = Dot(q, LeafDir(g, a)), n = Dot(q, LeafNormal(g, a)) - mid;
  if (!(u >= .2f && u <= g.len + .04f && p[2] >= g.z0 && p[2] <= g.z1)) {
    m.side = 0;
    return o;
  }
  if (!m.side) {
    if (std::fabs(n) >= l.pushR) m.side = n > 0.f ? 1 : -1;
    return o;
  }
  const float side = float(m.side), pen = l.pushR - side * n;
  if (!(pen > 0.f)) return o;
  if (pen > l.pushMaxM) {
    m.side = 0;
    return o;
  }
  const float rho = std::max(std::hypot(Dot(q, g.closed), Dot(q, g.out)), .2f), maxRad = g.maxDeg * hp::pi / 180.f;
  const float touch = std::clamp((HandAngle(g, p) - std::asin(std::clamp((side * l.pushR + mid) / rho, -1.f, 1.f))) / maxRad, 0.f, 1.f);
  const float want = m.side > 0 ? std::min(touch, ratio) : std::max(touch, ratio);
  const float stepMax = (dtS > 0.f && Fin(dtS) ? std::min(dtS, .2f) : 0.f) * l.doorRateRadS / maxRad;
  o.contact = true;
  o.want = ratio + std::clamp(want - ratio, -stepMax, stepMax);
  o.shut = m.side > 0 && o.want <= l.latchRatio;
  if (o.shut) m.side = 0;
  return o;
}

// Why a held door is let go before the hand opens (the first that holds).
enum DropWhy : uint8_t { kDropNone = 0, kDropRow, kDropGate, kDropHand, kDropCar, kDropDoor, kDropMoving, kDropDriver, kDropEntering, kDropWhyCount };
inline constexpr std::array<const char*, kDropWhyCount> kDropWhyNames{"none", "row off", "gate closed", "hand not free", "car gone",
                                                                      "door gone / broken off", "car moving", "living driver", "getting in"};
struct DropIn {
  bool row = true, gate = true, hand = true, car = true, door = true;
  float carMps = 0;
  bool driver = false, entering = false;
};
inline DropWhy DropCheck(const DropIn& i, const Levers& l) {
  if (!i.row) return kDropRow;
  if (!i.gate) return kDropGate;
  if (!i.hand) return kDropHand;
  if (!i.car) return kDropCar;
  if (!i.door) return kDropDoor;
  if (!(i.carMps <= l.doorCarMps)) return kDropMoving;
  if (i.driver) return kDropDriver;
  if (i.entering) return kDropEntering;
  return kDropNone;
}

// The hand script "door" (quest_hand_inject.h kDoor, debug.gta4.xr_hand_script): where the right grip goes (local) t seconds
// into a phase; a0 = the leaf's angle (rad) when the phase began. Pull: 50 deg along the handle's arc in 1.5 s; open: off the
// leaf by 30 cm on its outer side; push: from there around to the closed side in 2 s.
inline bool DoorScriptAt(const char* phase, float t, const DoorGeom& g, float a0, V3* out) {
  const auto is = [&](const char* n) {
    const char* p = phase;
    while (*p && *p == *n) ++p, ++n;
    return *p == *n;
  };
  if (!phase || !g.ok || !Fin(t) || !Fin(a0)) return false;
  constexpr float k50 = 50.f * hp::pi / 180.f;
  const auto at = [&](float a, float off) { return LeafPoint(g, a, g.handle, g.hinge[2], off); };
  const float d = std::asin(std::min(.30f / std::max(g.handle, .4f), 1.f));
  if (is("door_reach")) *out = at(0.f, .25f * (1.f - std::clamp(t, 0.f, 1.f)));
  else if (is("door_squeeze")) *out = at(0.f, 0.f);
  else if (is("door_pull")) *out = at(k50 * std::clamp(t / 1.5f, 0.f, 1.f), 0.f);
  else if (is("door_wait")) *out = at(k50, 0.f);
  else if (is("door_open")) *out = at(a0 + d * std::clamp(t / .6f, 0.f, 1.f), 0.f);
  else if (is("door_push")) *out = at(a0 + d + (-.10f - a0 - d) * std::clamp(t / 2.f, 0.f, 1.f), 0.f);
  else if (is("door_back")) *out = at(0.f, .30f);
  else return false;
  return v::finite(*out);
}

// ============================================== windscreen / rear glass ==============================================
// prev / now: the tip (local) one tick apart. A hit = the tip crosses the cabin's slanted front (screen 0, component 28) or
// back (screen 1, component 29) face inward this tick, between the cabin sides (5 cm in) and between the belt and the
// roof, at glassMps or more along the face normal and a local swing of glassMps or more (RDR1 GLASS; the hands module's
// GlassStep rule for the side panes).
enum ScreenFail : uint8_t { kScreenHit = 0, kScreenHull, kScreenEdge, kScreenSpan, kScreenSpeed, kScreenFailCount };
inline constexpr std::array<const char*, kScreenFailCount> kScreenFailNames{"hit", "hull", "edge", "span", "speed"};
struct ScreenHit {
  int screen = -1;  // 0 windscreen, 1 rear glass
  float approach = 0;
  ScreenFail fail = kScreenHull;
};
inline ScreenHit ScreenStep(const Hull& h, V3 prev, V3 now, float dtS, float glassMps, float localMps) {
  ScreenHit r{};
  const Piece& cb = h.piece[kCabin];
  if (!h.ok || !cb.ok || !v::finite(prev) || !v::finite(now) || !(dtS > 1e-3f) || dtS > .2f) return r;
  r.fail = kScreenEdge;
  for (int s = 0; s < 2; ++s) {
    const Plane& q = cb.p[size_t(s == 0 ? kFaceFront : kFaceBack)];
    const float a = Dot(q.n, prev) - q.d, b = Dot(q.n, now) - q.d;
    if (!(a > 0.f && b <= 0.f && b >= -.25f) || a > 1.2f) continue;
    r.fail = kScreenSpan;
    const auto inSpan = [&](V3 p) {
      return Dot(cb.p[kFaceRight].n, p) - cb.p[kFaceRight].d <= -.05f && Dot(cb.p[kFaceLeft].n, p) - cb.p[kFaceLeft].d <= -.05f &&
             p[2] >= h.beltZ && p[2] <= h.topZ;
    };
    if (!inSpan(now)) continue;
    r.approach = (a - b) / dtS;
    r.fail = kScreenSpeed;
    if (!(r.approach >= glassMps) || !(Fin(localMps) && localMps >= glassMps)) continue;
    r.screen = s;
    r.fail = kScreenHit;
    return r;
  }
  return r;
}
// The engine's window components of the screens (sub_82595D10: 28 -> the car's +forward row, 29 -> -forward).
inline constexpr std::array<uint32_t, 2> kScreenComponent{28u, 29u};
// sub_82595D10 / sub_82598498 read the component as *(0x82AA409C + 4 x index) with 32-bit address arithmetic: an index
// that lands that read on a guest word holding the component (gta4_vr_hands.cpp SmashScreen).
inline constexpr uint32_t kWindowTable = 0x82AA409Cu;
inline uint32_t IndexForWord(uint32_t wordAddr) { return uint32_t(wordAddr - kWindowTable) >> 2; }
inline uint32_t WordOfIndex(uint32_t index) { return uint32_t(index << 2) + kWindowTable; }

// ============================================== stop test (unattended visual check) ==============================================
// debug.gta4.vr_hcar_test stop[:cm]: the right hand put on the outside of the nearest car side (the front door, mid band,
// palm toward the car), cm deep inside it; the clip must take it back to the surface. Local target and palm rows.
struct StopPose {
  bool ok = false;
  V3 grip{};     // world
  Rows rows{};   // palm rows: S, F (along the car, forward), N (palm normal, out of the palm = into the car)
  V3 surface{};  // the side surface point (world)
  int side = 0;  // -1 left, +1 right
};
// cabin: the side glass at the cabin's mid height instead (chest height: in the arm's reach of a player beside the car).
inline StopPose StopTestPose(const CarIn& car, V3 player, float depthM, const Levers& l, bool cabin = false) {
  StopPose s{};
  if (!car.hull.ok || !car.m.ok || !v::finite(player)) return s;
  const V3 pl = ToLocal(car.m, player);
  const Box& b = car.box;
  s.side = pl[0] < .5f * (b.mn[0] + b.mx[0]) ? -1 : 1;
  const DoorGeom g = DoorAt(b, s.side < 0 ? 0 : 1, car.open.twoDoor, l);
  if (!g.ok) return s;
  const float inset = cabin ? l.cabInset : l.sideInset;
  const float x = s.side < 0 ? b.mn[0] + inset : b.mx[0] - inset;
  const V3 surfL{x, .5f * (g.y0 + g.y1), cabin ? .5f * (car.hull.beltZ + car.hull.topZ) : g.hinge[2] - .12f};
  const V3 inward{-float(s.side), 0, 0};
  // the palm centre `depth` inside the face (the palm probe touches at r + skin)
  const V3 gripL = Add(surfL, Mul(inward, depthM - .04f));
  s.surface = ToWorld(car.m, surfL);
  s.grip = ToWorld(car.m, gripL);
  const V3 N = DirToWorld(car.m, inward), F = DirToWorld(car.m, V3{0, 0, 1});
  s.rows = {v::normalized(v::cross(F, N)), F, N};
  s.ok = v::finite(s.grip);
  return s;
}
// The OpenXR grip axes (x, y, z) of palm rows (the inverse of PalmRows): F = -(y + z)/sqrt2, N = right ? -x : x, and the
// grip's y / z span the plane orthogonal to x with F between -y and -z: y = -(F + Sx)/sqrt2, z = -(F - Sx)/sqrt2 where
// Sx = x cross F (right-handed grip frame: y = z cross x).
struct GripAxes {
  V3 x{}, y{}, z{};
};
inline GripAxes AxesFromRows(const Rows& rows, bool right) {
  GripAxes a{};
  constexpr float k = .70710678f;
  const V3 F = v::normalized(rows[1]), N = v::normalized(rows[2]);
  a.x = right ? Mul(N, -1.f) : N;
  const V3 w = v::normalized(v::cross(a.x, F));  // in the y-z plane, orthogonal to F
  // F = -(y + z) k and w = (y - z) k (y, z orthonormal): y = (-F + w) k, z = (-F - w) k
  a.y = Mul(Add(Mul(F, -1.f), w), k);
  a.z = Mul(Sub(Mul(F, -1.f), w), k);
  return a;
}

}  // namespace gta4_vr_hcar
