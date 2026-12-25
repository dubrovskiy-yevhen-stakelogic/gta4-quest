// AppSW motion vectors of a cutscene's cast. Pure logic (std only), included by xr_appsw_actors_logic.h; host test
// quest/xr/tests/xr_appsw_cast_tests.cpp.
//
// While a cutscene plays the title hides the pool's peds and vehicles (sub_821E6660) and animates its own objects
// (CCutsceneObject, a CObject), which are in neither pool: ScanPools never sees them, so they had the vectors of a still
// world point. They are listed in the cast table; peds move by their skeleton, not by one matrix. So here:
//   * ScanCast reads the cast table: a ped (a skeleton with the human bones) gives the world matrices of its joints
//     (CastPose), any other object one box in its root matrix (ActorPose, the blocks of xr_appsw_actors_logic.h);
//   * MakeParts turns the joints into rigid parts: a capsule (joint -> child joint or tip, a radius per bone) and the
//     matrix that carries it (RDR1 runtime/SpaceWarpBones.h);
//   * BuildCast pairs the parts of N and N-1: D = Gprev * inverse(Gcur) takes a world point that rides on the part back
//     to where it was; the pass takes, for a pixel's world point, the part with the nearest axis whose capsule holds it.
// World points are kept relative to the left eye of N (formed in double), so the shader's floats stay small.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_actors {

constexpr uint32_t kCastTable = 0x82B96F18u;   // u32 CCutsceneObject* [slots]
constexpr uint32_t kCastCount = 0x82B96E90u;   // slots used
constexpr uint32_t kCastVtable = 0x82023B44u;
constexpr uint32_t kCastUsed = 684;            // u8: in the current cutscene's cast
constexpr uint32_t kCastKind = 788;            // u32: 1 = vehicle model, 2 = other object
constexpr uint32_t kEntityFlags = 36, kEntityVisible = 1u << 26;
constexpr uint32_t kMaxCastSlots = 128;
constexpr uint32_t kMaxCast = 7;               // skeletons per frame
constexpr float kCastRangeM = 25.0f;           // beyond: one box around the pelvis

enum Joint : uint8_t {
  kJHead, kJNeck, kJSpineTop, kJSpineMid, kJPelvis,
  kJArmL, kJForearmL, kJHandL, kJArmR, kJForearmR, kJHandR,
  kJThighL, kJCalfL, kJFootL, kJToeL, kJThighR, kJCalfR, kJFootR, kJToeR,
  kJointCount
};
// Bone ids of the ped skeleton (sub_8247DD10(skeleton data, id) -> index).
constexpr uint16_t kJointIds[kJointCount] = {1205, 1204, 13985, 1203, 417, 1217, 1218, 1219, 1224, 1225,
                                             1232, 418,  419,   420,  421, 423,  424,  425,  426};
using JointMap = std::array<int16_t, kJointCount>;  // -1 = the skeleton has no such bone
inline bool Humanoid(const JointMap& m) {
  for (int k : {kJHead, kJPelvis, kJSpineTop, kJArmL, kJForearmL, kJArmR, kJForearmR, kJThighL, kJCalfL, kJThighR, kJCalfR})
    if (m[size_t(k)] < 0) return false;
  return true;
}

struct CastPose {
  uint32_t id = 0;      // the object's guest address
  uint32_t layout = 0;  // its skeleton data (the pair must have the same)
  uint16_t model = 0;
  uint32_t mask = 0;    // joints read
  float dist = 0.0f;
  float m[kJointCount][12] = {};  // rows x, y, z axis, position (ActorPose::m)
};

// ---- parts ----
constexpr uint32_t kMaxParts = 16;
struct PartSpec {
  uint8_t a, b;         // the segment's joints; b = kJointCount: a tip `extend` beyond a, away from `from`
  uint8_t from, motion;  // motion = the joint whose matrix carries the part
  float radius, extend;
};
constexpr PartSpec kParts[kMaxParts] = {
    {kJHead, kJointCount, kJNeck, kJHead, 0.14f, 0.16f},
    {kJSpineTop, kJNeck, kJointCount, kJSpineTop, 0.19f, 0.0f},
    {kJPelvis, kJSpineTop, kJointCount, kJSpineMid, 0.18f, 0.0f},
    {kJThighL, kJThighR, kJointCount, kJPelvis, 0.16f, 0.0f},
    {kJArmL, kJForearmL, kJointCount, kJArmL, 0.085f, 0.0f},
    {kJForearmL, kJHandL, kJointCount, kJForearmL, 0.07f, 0.0f},
    {kJHandL, kJointCount, kJForearmL, kJHandL, 0.08f, 0.12f},
    {kJArmR, kJForearmR, kJointCount, kJArmR, 0.085f, 0.0f},
    {kJForearmR, kJHandR, kJointCount, kJForearmR, 0.07f, 0.0f},
    {kJHandR, kJointCount, kJForearmR, kJHandR, 0.08f, 0.12f},
    {kJThighL, kJCalfL, kJointCount, kJThighL, 0.11f, 0.0f},
    {kJCalfL, kJFootL, kJointCount, kJCalfL, 0.085f, 0.0f},
    {kJFootL, kJToeL, kJointCount, kJFootL, 0.07f, 0.0f},
    {kJThighR, kJCalfR, kJointCount, kJThighR, 0.11f, 0.0f},
    {kJCalfR, kJFootR, kJointCount, kJCalfR, 0.085f, 0.0f},
    {kJFootR, kJToeR, kJointCount, kJFootR, 0.07f, 0.0f}};
constexpr float kMaxSegmentM = 1.0f, kMaxReachM = 3.0f;
constexpr double kMaxStepCastM = 1.5;  // per pair: beyond = another pose (a scene change), camera vectors

struct Part {
  double a[3], b[3];  // world
  float radius;
  uint8_t spec, motion;
};
inline uint32_t MakeParts(const CastPose& c, Part out[kMaxParts]) {
  uint32_t n = 0;
  const auto has = [&](uint32_t j) { return j < kJointCount && (c.mask >> j & 1u); };
  for (uint32_t s = 0; s < kMaxParts; ++s) {
    const PartSpec& p = kParts[s];
    if (!has(p.a)) continue;
    const uint32_t carrier = has(p.motion) ? p.motion : p.a;
    Part& o = out[n];
    const float* a = c.m[p.a] + 9;
    const float* end = nullptr;
    if (p.b < kJointCount) {
      if (has(p.b)) end = c.m[p.b] + 9;
      if (!end && p.b != kJToeL && p.b != kJToeR && p.b != kJHandL && p.b != kJHandR && p.b != kJFootL && p.b != kJFootR)
        continue;
    }
    double d[3] = {0.0, 0.0, 0.0};
    if (end) {
      for (int i = 0; i < 3; ++i) d[i] = double(end[i]) - a[i];
    } else if (p.b == kJointCount) {  // the tip
      if (!has(p.from)) continue;
      const float* f = c.m[p.from] + 9;
      for (int i = 0; i < 3; ++i) d[i] = double(a[i]) - f[i];
      const double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      if (!(l > 1e-4)) continue;
      for (double& v : d) v *= p.extend / l;
    }  // else the end joint is missing: a ball at the joint
    if (!(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= double(kMaxSegmentM) * kMaxSegmentM)) continue;
    for (int i = 0; i < 3; ++i) {
      o.a[i] = a[i];
      o.b[i] = double(a[i]) + d[i];
    }
    o.radius = p.radius;
    o.spec = uint8_t(s);
    o.motion = uint8_t(carrier);
    ++n;
  }
  return n;
}

// ---- the pass's data (std140, xr_appsw_mv.frag) ----
constexpr uint32_t kMaxCastParts = kMaxCast * kMaxParts;
struct GpuCastActor {
  float rect[2][4];  // per eye: guest NDC x0 y0 x1 y1
  float sphere[4];   // around all parts: centre (relative to the left eye of N), radius^2
  float range[4];    // first part, count
};
struct GpuCastPart {
  float a[4];     // segment start, radius^2
  float b[4];     // segment end, 1 / length^2 (0 = a ball)
  float d[3][4];  // rows of [R | t]: the point's position in N-1
};
struct GpuCast {
  float toWorld[2][16];    // per eye: guest NDC of N -> world relative to the left eye of N
  float toPrev[2][16];     // per eye: that world -> clip of N-1
  GpuCastActor actors[kMaxCast];
  GpuCastPart parts[kMaxCastParts];
};
static_assert(sizeof(GpuCast) == 256 + 64 * kMaxCast + 80 * kMaxCastParts, "std140 layout of xr_appsw_mv.frag");

enum CastResult : uint8_t { kCastWritten = 0, kCastNoPrev, kCastJump, kCastStill, kCastOffscreen, kCastMath, kCastResults };
struct CastStats {
  uint32_t result[kCastResults] = {};
  uint32_t parts = 0;
  double max_step_m = 0.0;
};

}  // namespace quest_actors
