// CLIMB BY HAND: ledges (out of the water, on foot) and ladders with the hands. Pure logic, std only (host tests:
// quest/vr/tests/run_vr_climb_tests.sh); the guest side is gta4_vr_climb.cpp.
//
// The hands' travel is measured in the ROOM (OpenXR LOCAL height): their world position rides on the climbing body.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_climb {

struct V3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
  V3 operator+(V3 b) const { return {x + b.x, y + b.y, z + b.z}; }
  V3 operator-(V3 b) const { return {x - b.x, y - b.y, z - b.z}; }
  V3 operator*(float s) const { return {x * s, y * s, z * s}; }
};
inline float Flat(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
inline bool Finite(V3 a) { return std::isfinite(a.x + a.y + a.z); }

constexpr float kGripOn = 0.60f, kGripOff = 0.35f;
struct GripEdge {
  bool down = false;
  bool Step(float grip) {  // true: squeezed now
    const bool was = down;
    down = was ? grip > kGripOff : grip >= kGripOn;
    return down && !was;
  }
};

// The hands of one update.
struct HandIn {
  bool ok = false;     // tracked, room height and world position known
  V3 world;
  float room_y = 0.0f;
  float grip = 0.0f;
};

// ---- ledges ----------------------------------------------------------------------------------------------------------
constexpr float kEdgeReachXY = 0.35f, kEdgeReachZ = 0.35f;  // hand to edge at the squeeze (the game's edge is not the drawn one)
constexpr float kEdgeReachWaterXY = 0.48f;  // in the water: there is no other use for a squeeze there, and one drifts
constexpr float kEdgeKeep = 0.70f;       // the body drifted away from the edge: the hold is lost
constexpr float kPullDown = 0.25f;       // the hand went down this much: climb out
constexpr float kBodyReach = 1.6f;       // hand to body at the squeeze (else the world hand is nonsense)
constexpr float kFootMinUp = 0.30f;      // on foot: only edges from the chest up (hips are the holsters')
constexpr float kFootMinAhead = 0.20f;   // on foot: only in front of the body (the shoulders are the holsters')

// Where the game's edge search (sub_826B34B8) has to start so that it covers the hand: it looks 0.1 m back to 0.9 m ahead and,
// with up = 1.8 and down = 0.3, from 1.8 m over the start to 0.3 m under it. The hand sits in the middle of both.
struct EdgeSearch {
  V3 at, ahead;
  float up = 1.8f, down = 0.3f;
};
inline EdgeSearch SearchAt(V3 hand, float yaw) {
  EdgeSearch s;
  s.ahead = {std::cos(yaw), std::sin(yaw), 0.0f};
  s.at = hand - s.ahead * 0.4f;
  s.at.z = hand.z - 1.2f;
  return s;
}
inline bool EdgeInHand(V3 edge, V3 hand, bool on_foot = true) {
  return Finite(edge) && Finite(hand) && Flat(edge - hand) <= (on_foot ? kEdgeReachXY : kEdgeReachWaterXY) && std::fabs(edge.z - hand.z) <= kEdgeReachZ;
}
inline bool MayGrabEdge(const HandIn& h, V3 body, float yaw, bool on_foot, bool weapon_in_hand) {
  if (!h.ok || !Finite(h.world) || !Finite(body)) return false;
  const V3 d = h.world - body;
  if (std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) > kBodyReach) return false;
  if (!on_foot) return true;
  return !weapon_in_hand && d.z >= kFootMinUp && d.x * std::cos(yaw) + d.y * std::sin(yaw) >= kFootMinAhead;
}

enum class LedgeEvent : uint8_t { kNone, kPull, kLost };
struct Ledge {
  int hand = -1;
  V3 edge;
  float room_y = 0.0f;
  bool pulled = false;
  bool Held() const { return hand >= 0; }
  void Grab(int h, V3 e, float y) { hand = h, edge = e, room_y = y, pulled = false; }
  void Reset() { *this = Ledge{}; }
  // kPull once per hold.
  LedgeEvent Step(const HandIn in[2]) {
    if (hand < 0) return LedgeEvent::kNone;
    const HandIn& h = in[hand];
    if (!h.ok || h.grip <= kGripOff || Flat(h.world - edge) > kEdgeKeep) return Reset(), LedgeEvent::kLost;
    room_y = std::max(room_y, h.room_y);  // reaching higher first is not a pull
    if (pulled || room_y - h.room_y < kPullDown) return LedgeEvent::kNone;
    pulled = true;
    return LedgeEvent::kPull;
  }
};

// ---- ladders ---------------------------------------------------------------------------------------------------------
constexpr float kRailReach = 0.45f;   // hand to the ladder's axis, level (rails and rungs, the drawn ladder is not the axis)
constexpr float kRailOver = 1.1f;     // the rails go on over the top end
constexpr float kRailUnder = 0.4f;
constexpr float kMaxClimbSpeed = 3.0f;    // m/s, the body behind the hand
constexpr float kTrackingJump = 0.35f;    // more than this between two updates is not an arm
constexpr float kTopLine = 0.75f;         // the game gets off at the top from exit z - 0.75 up ...
constexpr float kBottomLine = 1.5f;       // ... and at the bottom from bottom z + 1.5 down
constexpr float kExitPull = 0.10f;        // pulled this far beyond the bottom line: get off
constexpr float kNoExitTop = 0.9f;        // a ladder without a way off at the top: stop here under its end
constexpr float kCommandTime = 0.6f;      // the game takes a command only when its idle pose is blended in

inline bool AtLadder(V3 hand, V3 top, V3 bottom) {
  if (!Finite(hand) || !Finite(top) || !Finite(bottom) || !(top.z > bottom.z)) return false;
  if (hand.z > top.z + kRailOver || hand.z < bottom.z - kRailUnder) return false;
  const float t = std::clamp((hand.z - bottom.z) / (top.z - bottom.z), 0.0f, 1.0f);
  return Flat(hand - (bottom + (top - bottom) * t)) <= kRailReach;
}

struct RungIn {
  bool ready = false;     // the game's ladder task idles (state 0): the body is ours
  float dt = 0.0f;
  float z = 0.0f;         // the task's target height now
  V3 top, bottom;
  float exit_z = 0.0f;    // the get-off point at the top
  bool can_exit = false;
  HandIn hand[2];
};
struct RungOut {
  bool move = false;
  float z = 0.0f;
  int command = 0;        // the game's: 1 up (gets off at the top), 2 down (gets off at the bottom)
  uint32_t grabbed = 0;   // hands that took hold in this update (haptics)
};
// Hand over hand: the hand that took hold last carries the body; when it lets go the other one, if it still holds, goes on.
struct Rungs {
  GripEdge edge[2];
  uint32_t held = 0;
  int driver = -1;
  bool latched = false;
  float y0 = 0.0f, z0 = 0.0f, last_y = 0.0f, start = 0.0f;
  int command = 0;
  float command_left = 0.0f;

  // On the way onto the ladder: hands that are closed since the grab that started it.
  void Begin(uint32_t holding) {
    *this = Rungs{};
    held = holding & 3u;
    for (int h = 0; h < 2; ++h)
      if (held >> h & 1u) edge[h].down = true, driver = h;
  }
  RungOut Step(const RungIn& in) {
    RungOut out;
    for (int h = 0; h < 2; ++h) {
      const uint32_t bit = 1u << h;
      const HandIn& hand = in.hand[h];
      const bool press = edge[h].Step(hand.ok ? hand.grip : 0.0f);
      if (press && AtLadder(hand.world, in.top, in.bottom)) {
        held |= bit, out.grabbed |= bit;
        driver = h, latched = false;
      } else if (!edge[h].down && (held & bit)) {
        held &= ~bit;
        if (driver == h) driver = held ? 1 - h : -1, latched = false;
      }
    }
    if (command_left > 0.0f && in.ready) {
      command_left -= in.dt;
      out.command = command;
    }
    if (!in.ready) command_left = 0.0f;  // taken (the game moves him now), or not on the ladder yet
    if (driver < 0 || !in.ready || !std::isfinite(in.z)) {
      latched = false;
      return out;
    }
    const float y = in.hand[driver].room_y;
    if (!latched || std::fabs(y - last_y) > kTrackingJump) {
      latched = true;
      y0 = last_y = y;
      z0 = start = in.z;
      return out;
    }
    last_y = y;
    const float want = z0 + (y0 - y);
    const float high = in.can_exit ? in.exit_z - kTopLine : in.top.z - kNoExitTop;
    const float line = in.bottom.z + kBottomLine, low = std::min(line, start);
    if (in.can_exit && want >= high) Order(1, &out);
    if (want < line && want < start - kExitPull) Order(2, &out);
    const float step = kMaxClimbSpeed * std::clamp(in.dt, 0.0f, 0.1f);
    const float bound = std::clamp(want, low, std::max(low, high));
    // past a limit the other direction works at once (under the lower one only after the pull that means "get off")
    if (want > bound || want < bound - 1.5f * kExitPull) y0 = y, z0 = bound;
    out.move = true;
    out.z = std::clamp(bound, in.z - step, in.z + step);
    return out;
  }

 private:
  void Order(int c, RungOut* out) {
    command = out->command = c;
    command_left = kCommandTime;
  }
};
// The body's place on a leaning ladder at height z: base = its xy at the bottom end (task288 +176 / +180).
inline V3 OnLadder(float z, V3 base, V3 top, V3 bottom) {
  const float h = top.z - bottom.z;
  const float t = h > 0.1f ? (z - bottom.z) / h : 0.0f;
  return {base.x + (top.x - bottom.x) * t, base.y + (top.y - bottom.y) * t, z};
}

// ---- who may -----------------------------------------------------------------------------------------------------------
struct ClimbGate {
  bool enabled = false, first_person = false, control = false, menu = false, ragdoll = false, vehicle = false, hands = false;
  bool Open() const { return enabled && first_person && control && !menu && !ragdoll && !vehicle && hands; }
};

}  // namespace gta4_vr_climb
