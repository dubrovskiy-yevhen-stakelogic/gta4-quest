// Interior rooms and portals for the rendered VR eyes. Pure logic (std only); the title side is gta4_vr_room.inc, the
// host test quest/vr/tests/vr_room_tests.cpp.
//
// 1. ROOM ANCHOR. A scene phase draws the interior room its portal tracker is in. sub_82518F68(tracker, target, pos):
//    with a vehicle / ped / object target the tracker starts every frame in the target's room and traces to the camera,
//    so an error lives for one frame. Without a target (every cutscene camera: its target getter returns 0) the tracker
//    only carries its room from the previous position to the new one: sub_825192B0 crosses at most one portal per call
//    and rescans the world only for jumps over 25 m. The authored camera path was made for that rule. The VR eye is not
//    on that path: the head offset changes which portals the segment of a camera cut passes, and a wrong room then stays
//    for the whole shot (windows without the world behind them, parts of the set missing).
//    Rule here: a tracker without a target follows the authored camera exactly as without VR (its room, position and
//    interior are kept per tracker), and the eye is traced from that room again every frame. The eye's room therefore
//    never depends on earlier head movement.
// 2. PORTAL MARGIN. The portal walk (sub_8251FE00) clips the view volume of ONE point, the left eye, to each portal. The
//    right eye sees past those edges: by ipd * (D - d) / d at distance D behind a portal at distance d. WidenPortal moves
//    the edges of the portal outward so that the left eye's volume through it contains the right eye's, plus kHeadM.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_room {

struct Vec {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec Cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(Vec a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(Vec a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// ---- 1. room anchor ----
constexpr float kStepM = 0.5f;      // the eye trace advances by this much per tracker update (one portal per update)
constexpr float kRescanM = 2.0f;    // an eye further from the shot than this (first person on an actor) is rescanned
constexpr float kSameM = 0.011f;    // the title ignores moves under 1 cm
constexpr int64_t kStaleMs = 1000;  // no update for this long: the kept state is forgotten

inline bool Same(Vec a, Vec b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
struct Anchor {
  bool valid = false;
  uint32_t interior = 0;
  uint32_t handle = 0;  // the interior's pool handle when it was stored (a freed or reused slot differs)
  int32_t room = 0;
  Vec pos{};
  Vec left{};  // the tracker's position when Track returned
  int64_t ms = 0;
};
struct TrackStats {
  uint32_t frames = 0, first = 0, lost = 0;  // tracker updates; without a kept state; the kept interior was gone
  uint32_t moved = 0, rescans = 0, steps = 0;  // the eye ended in another room than the shot; rescans; eye updates
  float offset_max = 0.0f;
  uint32_t shot_interior = 0, eye_interior = 0;
  int32_t shot_room = 0, eye_room = 0;
};

// Tracker: Interior(), Room(), Handle(interior) (0 = not a live interior), Place(interior, room, pos) (room <= 0 =
// outside), Pos(), Fresh() (placed by the title or a script, not updated since), Step(pos) (the title's update), Rescan() (the next Step looks the room up in the world).
template <class Tracker>
inline void Track(Tracker& t, Anchor& a, Vec shot, Vec eye, int64_t now_ms, TrackStats& st) {
  ++st.frames;
  if (a.valid && (now_ms < a.ms || now_ms - a.ms > kStaleMs)) a.valid = false;
  if (a.valid && (t.Fresh() || !Same(t.Pos(), a.left))) a.valid = false;  // placed by someone else: that stands
  if (a.valid && a.room > 0 && (!a.handle || t.Handle(a.interior) != a.handle)) {
    a.valid = false;
    ++st.lost;
  }
  if (a.valid) {
    t.Place(a.room > 0 ? a.interior : 0u, a.room > 0 ? a.room : 0, a.pos);
  } else {
    ++st.first;
  }
  t.Step(shot);  // exactly the title's own frame
  a.interior = t.Interior();
  a.room = t.Room();
  a.handle = a.interior && a.room > 0 ? t.Handle(a.interior) : 0u;
  a.pos = shot;
  a.ms = now_ms;
  a.valid = true;
  st.shot_interior = a.interior;
  st.shot_room = a.room;
  const Vec d = eye - shot;
  const float distance = Length(d);
  if (std::isfinite(distance) && distance >= kSameM) {
    st.offset_max = std::max(st.offset_max, distance);
    if (distance > kRescanM) {
      t.Rescan();
      t.Step(eye);
      ++st.rescans;
      ++st.steps;
    } else {
      const int n = std::max(1, int(std::ceil(distance / kStepM)));
      for (int i = 1; i <= n; ++i) t.Step(i == n ? eye : shot + d * (float(i) / float(n)));
      st.steps += uint32_t(n);
    }
  }
  st.eye_interior = t.Interior();
  st.eye_room = t.Room();
  if (st.eye_interior != a.interior || st.eye_room != a.room) ++st.moved;
  a.left = t.Pos();
}

// ---- 2. portal margin ----
constexpr float kHeadM = 0.05f;      // head movement between the culling pose and the shown pose
constexpr float kWidenMaxM = 3.0f;

// How far (metres, in the portal's plane) the edges must move for the left eye's volume to contain the right eye's:
// the right eye's ray through a corner is parallel to the left eye's ray through corner + s (s below); every point
// further along the first ray lies between the two.
inline float PortalWiden(const Vec c[4], Vec left, Vec right, float head_m) {
  const Vec n0 = Cross(c[1] - c[0], c[2] - c[1]);
  const float l = Length(n0);
  if (!(l > 1e-8f) || !Finite(n0)) return head_m;
  const Vec n = n0 * (1.0f / l);
  const float dl = Dot(c[0] - left, n), dr = Dot(c[0] - right, n);
  float s = 0.0f;
  if (Length(right - left) > 1e-5f) {
    if (std::fabs(dr) < 0.01f || std::fabs(dl) < 0.01f || (dl > 0.0f) != (dr > 0.0f)) return kWidenMaxM;
    for (int i = 0; i < 4; ++i) {
      const Vec hit = left + (c[i] - right) * (dl / dr);
      s = std::max(s, Length(hit - c[i]));
    }
  }
  const float w = s + head_m;
  return std::isfinite(w) ? std::min(w, kWidenMaxM) : kWidenMaxM;
}
// The quad (corners in ring order) with every edge moved outward by w.
inline void WidenPortal(Vec c[4], float w) {
  Vec o[4];
  for (int i = 0; i < 4; ++i) {
    o[i] = c[i];
    for (int k : {1, 3}) {
      const Vec e = c[i] - c[(i + k) & 3];
      const float l = Length(e);
      if (l > 1e-4f) o[i] = o[i] + e * (w / l);
    }
  }
  for (int i = 0; i < 4; ++i) c[i] = o[i];
}

}  // namespace gta4_vr_room
