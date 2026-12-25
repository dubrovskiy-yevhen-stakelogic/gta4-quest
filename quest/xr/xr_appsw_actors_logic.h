// Actor / vehicle RIGID motion vectors for AppSW P2, the port of RDR1 runtime/SpaceWarpActors.h:1-25 (the RDR1 VR kit)
// onto GTA IV's camera-only P2 pass (xr_appsw_logic.h, quest/xr/shaders/xr_appsw_mv.frag). std only: host test
// quest/xr/tests/xr_appsw_actors_tests.cpp (bash quest/xr/tests/run_xr_appsw_actors_tests.sh).
//
// Why: with camera-only vectors every moving car / pedestrian gets the motion of a STILL world point at its depth, so
// the compositor's synthesized frame puts traffic where it would be if it had stood still (RDR1 memory
// rdr1-motion-vectors-track: "NPCs judder at 36 with camera-only MVs"; in GTA IV traffic is the main source).
//
// Pipeline (RDR1's, with GTA IV's sources):
//   * title main thread, the Scene->GBuffer phase hook (gta4_native_hooks.cpp sub_8267D528, right after FrameCamera /
//     FrameProjection of the same call - the draw list of this frame is built from these matrices): ScanPools reads the
//     vehicle pool (*0x82FB0700, the pool GET_CAR_MODEL / GET_CAR_COORDINATES look handles up in: G41 sub_82595458,
//     sub_8259EEB8) and the ped pool (*0x831D5388, GET_CHAR_COORDINATES sub_825BA9C8; the loop G10 sub_8225D6xx:
//     +0 objects, +4 flag bytes (0x80 = free), +8 size, +12 object size); per live entity its matrix *(entity + 32)
//     (rows right, forward, up, position; Z-up world, metres; as PlayerAnchor), its model's bounding box
//     (model index u16 at entity + 46 -> *(0x82B3A1A0 + 4 * index) -> CBaseModelInfo + 32 min / + 48 max, the
//     GET_MODEL_DIMENSIONS layout: G43 sub_825D2CA0); peds sitting in a vehicle are left out (the vehicle covers them);
//     the nearest kMaxActors within kVehicleRangeM / kPedRangeM of the camera -> quest_xr::FrameActors (keyed by the
//     camera FIFO seq of that FrameCamera call, xr_appsw_actors.inc);
//   * XR thread, the P2 UBO fill of pair N (xr_appsw_presenter.inc): the sets of N and N-1 (by their records' cam_seq)
//     -> BuildBlock per eye: actors present in both (same entity, same kind) that moved get two matrices:
//       toLocal = current guest NDC -> the actor's MODEL space (membership: its padded model box), and
//       toPrev  = current guest NDC -> previous clip (Mprev * inverse(Mcur) applied to the pixel's world position, then
//                 the previous eye);
//   * xr_appsw_mv.frag: a pixel (not sky) whose depth-reconstructed point lies in an actor's box takes that actor's
//     reprojection instead of the camera's (the first block in order: nearest first). Wheels / limbs move with the root.
//
// Named deviations from RDR1 (SpaceWarpActors.h):
//   * membership = the actor's ORIENTED model box (vehicles are long boxes, not upright cylinders), padded by half the
//     root step + kPadM; the bottom raised by kBottomVehM / kBottomPedM (RDR1 bottom 0.06 - 0.15 m: no road claimed);
//   * per-bone parts (RDR1 SpaceWarpBones.h) for a cutscene's cast only (xr_appsw_cast_logic.h), else roots;
//   * max step per pair kMaxStepVehM 6 m for vehicles (RDR1 1.5 m is a walking human's bound; 200 km/h over two
//     36 Hz pairs = 3.1 m), kMaxStepPedM 1.5 m for peds;
//   * GTA IV matrices are metres (unitsPerMetre 1).
// Precision (as AppswReprojection): every product is double, the eye-relative translations (entity - eye) are formed
// in double before any matrix with world-size numbers is inverted, the shader's floats see eye-relative values only.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "xr_appsw_cast_logic.h"

namespace quest_actors {

// ---------------------------------------------------------------------------------------------- the set --
constexpr uint32_t kMaxPoolActors = 24;  // per frame from the vehicle / ped pools (title scan)
constexpr uint32_t kMaxActors = 40;      // with the held weapon and a cutscene's objects
constexpr uint32_t kMaxGpu = 16;     // blocks per eye (UBO; the pass loops over these)
constexpr uint8_t kKindVehicle = 0, kKindPed = 1, kKindWeapon = 2, kKindProp = 3;  // prop: a cutscene object

struct ActorPose {
  uint32_t id = 0;  // the entity's guest address (a pool slot; reuse within a pair = a jump / turn / box change)
  uint8_t kind = kKindVehicle;
  uint8_t box_fallback = 0;  // 1 = the model box was unreadable: the kind's default box
  uint16_t model = 0;
  float m[12] = {};          // rows r (0..2), f (3..5), u (6..8), position (9..11): world = p + x r + y f + z u
  float lo[3] = {}, hi[3] = {};  // the model box (model space, metres)
  float dist = 0.0f;         // from the camera at the scan (the order)
};
struct ActorSet {
  uint64_t serial = 0;  // scan number (0 = none)
  uint32_t count = 0;
  uint32_t player = 0;  // the player's ped (its guest address = ActorPose::id; 0 unknown): PLAYER RIG below
  ActorPose a[kMaxActors];
  uint32_t scene = 0;       // changes at every camera cut of a cutscene, its start and its end (0: none so far)
  uint32_t cast_count = 0;  // a cutscene's peds (xr_appsw_cast_logic.h)
  CastPose cast[kMaxCast];
};

// ---------------------------------------------------------------------------------------------- title scan --
constexpr uint32_t kVehPoolPtr = 0x82FB0700u, kPedPoolPtr = 0x831D5388u, kModelInfoTable = 0x82B3A1A0u;
constexpr uint32_t kEntityMatrix = 32, kEntityModel = 46, kPedFlags = 572, kPedVehicle = 2688;
constexpr uint32_t kPedInVehicleBit = 0x20000000u;
constexpr uint32_t kModelMin = 32, kModelMax = 48;
constexpr float kVehicleRangeM = 80.0f, kPedRangeM = 40.0f;
constexpr uint32_t kPoolSizeMax = 4096, kPoolItemMin = 64, kPoolItemMax = 65536;
constexpr uint32_t kMaxCandidates = 128;  // in-range entities considered (beyond: dropped, counted)

// The guest heap range the VR readers trust (gta4_vr_ghost.cpp GuestPtr / carblob MatrixPtrOk): [0x40000000,
// 0xF0000000 - size], 4-aligned.
inline bool GuestPtrOk(uint32_t p, uint32_t size = 4) {
  return p >= 0x40000000u && p <= 0xF0000000u - size && !(p & 3u);
}
// A model box the pass can use: finite, hi > lo by 5 cm .. 40 m on every axis, |values| < 50 m.
inline bool BoxOk(const float lo[3], const float hi[3]) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(lo[i]) || !std::isfinite(hi[i])) return false;
    const float e = hi[i] - lo[i];
    if (!(e >= 0.05f && e <= 40.0f) || std::fabs(lo[i]) > 50.0f || std::fabs(hi[i]) > 50.0f) return false;
  }
  return true;
}
inline void DefaultBox(uint8_t kind, float lo[3], float hi[3]) {
  if (kind == kKindVehicle) {
    const float l[3] = {-1.1f, -2.6f, -0.9f}, h[3] = {1.1f, 2.6f, 1.6f};
    std::memcpy(lo, l, sizeof(l));
    std::memcpy(hi, h, sizeof(h));
  } else {
    const float l[3] = {-0.45f, -0.45f, -1.0f}, h[3] = {0.45f, 0.45f, 0.95f};
    std::memcpy(lo, l, sizeof(l));
    std::memcpy(hi, h, sizeof(h));
  }
}
// A rotation basis the pass can invert: finite, each axis length 0.9 .. 1.1, position finite and |p| < 1e5.
inline bool MatrixOk(const float m[12]) {
  for (int i = 0; i < 12; ++i)
    if (!std::isfinite(m[i])) return false;
  for (int a = 0; a < 3; ++a) {
    const float l = std::sqrt(m[3 * a] * m[3 * a] + m[3 * a + 1] * m[3 * a + 1] + m[3 * a + 2] * m[3 * a + 2]);
    if (!(l >= 0.9f && l <= 1.1f)) return false;
  }
  for (int i = 9; i < 12; ++i)
    if (std::fabs(m[i]) > 1e5f) return false;
  return true;
}

struct ScanStats {
  uint32_t vehicles = 0, peds = 0;            // live entities seen
  uint32_t in_vehicle = 0, bad_matrix = 0;    // left out
  uint32_t far = 0, bad_pool = 0, box_fallback = 0, dropped = 0;  // dropped = beyond kMaxActors / kMaxCandidates
  uint32_t hidden = 0;  // cutscene: pool entities the title does not draw, left out
  // cutscene cast: scans, objects drawn, of them peds (skeleton joints) / peds as one box / vehicles and props; left out:
  // not visible, no usable matrix, too far or beyond the limits
  uint32_t cast_scans = 0, cast = 0, cast_peds = 0, cast_box = 0, cast_props = 0;
  uint32_t cast_hidden = 0, cast_bad = 0, cast_far = 0;
  uint32_t us = 0;  // the scan's title-thread time (set by the caller; the 5 s line's avg / max)
};

// Mem: U8(addr), U16(addr), U32(addr), F32(addr) big-endian guest loads (the title: REX loads; the host test: a fake).
// cam = the camera position (view inverse row 3). Returns the kept count; out sorted nearest first.
// visible_only (a cutscene): entities the title does not draw are left out.
template <class Mem>
inline uint32_t ScanPools(const Mem& mem, const float cam[3], ActorSet* out, ScanStats* st, bool visible_only = false) {
  out->count = 0;
  out->cast_count = 0;
  ActorPose cand[kMaxCandidates];  // (the in-range entities; ~10 KB of stack)
  uint32_t n = 0;
  const auto consider = [&](const ActorPose& a) {
    if (n < kMaxCandidates) {
      cand[n++] = a;
    } else {
      ++st->dropped;
    }
  };
  for (int pool_kind = 0; pool_kind < 2; ++pool_kind) {
    const uint8_t kind = pool_kind == 0 ? kKindVehicle : kKindPed;
    const uint32_t pool = mem.U32(pool_kind == 0 ? kVehPoolPtr : kPedPoolPtr);
    if (!GuestPtrOk(pool, 16)) {
      ++st->bad_pool;
      continue;
    }
    const uint32_t objects = mem.U32(pool), flags = mem.U32(pool + 4), size = mem.U32(pool + 8),
                   item = mem.U32(pool + 12);
    if (!GuestPtrOk(objects) || !GuestPtrOk(flags & ~3u, 4) || size > kPoolSizeMax || item < kPoolItemMin ||
        item > kPoolItemMax || !GuestPtrOk(objects + (size ? size - 1 : 0) * item, 4)) {
      ++st->bad_pool;
      continue;
    }
    const float range = kind == kKindVehicle ? kVehicleRangeM : kPedRangeM;
    for (uint32_t i = 0; i < size; ++i) {
      if (mem.U8(flags + i) & 0x80u) continue;  // free slot
      const uint32_t e = objects + i * item;
      ++(kind == kKindVehicle ? st->vehicles : st->peds);
      if (visible_only && !(mem.U32(e + kEntityFlags) & kEntityVisible)) {
        ++st->hidden;
        continue;
      }
      if (kind == kKindPed && (mem.U32(e + kPedFlags) & kPedInVehicleBit) && mem.U32(e + kPedVehicle)) {
        ++st->in_vehicle;
        continue;
      }
      // A ragdoll has no single rigid transform. Removing it in either
      // half of the pair also prevents a stand-up jump on re-entry.
      if (kind == kKindPed && item >= 1804 && mem.U32(e + 1800) == 6u) continue;
      const uint32_t mp = mem.U32(e + kEntityMatrix);
      if (!GuestPtrOk(mp, 64)) {
        ++st->bad_matrix;
        continue;
      }
      ActorPose a;
      a.id = e;
      a.kind = kind;
      for (int k = 0; k < 3; ++k) {
        a.m[k] = mem.F32(mp + 4 * k);
        a.m[3 + k] = mem.F32(mp + 16 + 4 * k);
        a.m[6 + k] = mem.F32(mp + 32 + 4 * k);
        a.m[9 + k] = mem.F32(mp + 48 + 4 * k);
      }
      if (!MatrixOk(a.m)) {
        ++st->bad_matrix;
        continue;
      }
      const float dx = a.m[9] - cam[0], dy = a.m[10] - cam[1], dz = a.m[11] - cam[2];
      a.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (!(a.dist <= range)) {
        ++st->far;
        continue;
      }
      a.model = mem.U16(e + kEntityModel);
      const uint32_t mi = mem.U32(kModelInfoTable + 4u * a.model);
      bool box = false;
      if (GuestPtrOk(mi, 64)) {
        for (int k = 0; k < 3; ++k) {
          a.lo[k] = mem.F32(mi + kModelMin + 4 * k);
          a.hi[k] = mem.F32(mi + kModelMax + 4 * k);
        }
        box = BoxOk(a.lo, a.hi);
      }
      if (!box) {
        DefaultBox(kind, a.lo, a.hi);
        a.box_fallback = 1;
        ++st->box_fallback;
      }
      consider(a);
    }
  }
  std::sort(cand, cand + n, [](const ActorPose& x, const ActorPose& y) { return x.dist < y.dist; });
  const uint32_t keep = std::min(n, kMaxPoolActors);
  st->dropped += n - keep;
  for (uint32_t i = 0; i < keep; ++i) out->a[i] = cand[i];
  out->count = keep;
  return keep;
}

template <class Mem>
inline void LoadMatrix(const Mem& mem, uint32_t at, float m[12]) {
  for (int r = 0; r < 4; ++r)
    for (int k = 0; k < 3; ++k) m[3 * r + k] = mem.F32(at + 16 * r + 4 * k);
}
inline ActorPose PelvisBox(const CastPose& c) {  // a ped as one upright box around the pelvis
  ActorPose a{};
  a.id = c.id;
  a.kind = kKindPed;
  a.model = c.model;
  a.m[0] = a.m[4] = a.m[8] = 1.0f;
  std::memcpy(a.m + 9, c.m[kJPelvis] + 9, 12);
  DefaultBox(kKindPed, a.lo, a.hi);
  a.dist = c.dist;
  return a;
}
// The cutscene's objects, after ScanPools / AddHeldWeapon of the same set. skeleton(object) -> its crSkeleton (+4 data,
// +20 world matrices, 64 bytes per bone; 0 = none); joints(data) -> const JointMap& of a skeleton data. Peds: CastPose,
// nearest first; objects: ActorPose in front of the pool's boxes (a prop inside a car keeps its own box).
template <class Mem, class Skeleton, class Joints>
inline void ScanCast(const Mem& mem, const float cam[3], Skeleton&& skeleton, Joints&& joints, ActorSet* set,
                     ScanStats* st) {
  ++st->cast_scans;
  set->cast_count = 0;
  ActorPose props[kMaxActors];
  uint32_t np = 0;
  const auto add_box = [&](const ActorPose& a) {
    if (np < kMaxActors) {
      props[np++] = a;
      return true;
    }
    ++st->cast_far;
    return false;
  };
  const auto pelvis_box = [&](const CastPose& c) {
    if (add_box(PelvisBox(c))) ++st->cast_box;
  };
  const uint32_t slots = std::min(mem.U32(kCastCount), kMaxCastSlots);
  for (uint32_t i = 0; i < slots; ++i) {
    const uint32_t e = mem.U32(kCastTable + 4 * i);
    if (!GuestPtrOk(e, 800) || mem.U32(e) != kCastVtable || !mem.U8(e + kCastUsed)) continue;
    if (!(mem.U32(e + kEntityFlags) & kEntityVisible)) {
      ++st->cast_hidden;
      continue;
    }
    ++st->cast;
    const uint16_t model = mem.U16(e + kEntityModel);
    const uint32_t skel = skeleton(e);
    const uint32_t data = GuestPtrOk(skel, 24) ? mem.U32(skel + 4) : 0u;
    const uint32_t globals = data ? mem.U32(skel + 20) : 0u;
    const uint32_t bones = GuestPtrOk(data, 24) ? mem.U16(data + 20) : 0u;
    const bool posed = GuestPtrOk(globals, 64) && bones > 0 && bones <= 256;
    const auto range = [&](const float* p) {
      const float dx = p[0] - cam[0], dy = p[1] - cam[1], dz = p[2] - cam[2];
      return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    if (posed) {
      const JointMap& map = joints(data);
      if (Humanoid(map)) {
        CastPose c;
        c.id = e;
        c.layout = data;
        c.model = model;
        const auto joint = [&](uint32_t j) {
          if (map[j] < 0 || uint32_t(map[j]) >= bones) return false;
          LoadMatrix(mem, globals + 64u * uint32_t(map[j]), c.m[j]);
          if (!MatrixOk(c.m[j])) return false;
          for (int k = 0; k < 3; ++k)
            if (std::fabs(c.m[j][9 + k] - c.m[kJPelvis][9 + k]) > kMaxReachM) return false;
          c.mask |= 1u << j;
          return true;
        };
        if (!joint(kJPelvis)) {
          ++st->cast_bad;
          continue;
        }
        for (uint32_t j = 0; j < kJointCount; ++j)
          if (j != kJPelvis) joint(j);
        c.dist = range(c.m[kJPelvis] + 9);
        if (!(c.dist <= kPedRangeM)) {
          ++st->cast_far;
          continue;
        }
        if (c.dist > kCastRangeM) {
          pelvis_box(c);
          continue;
        }
        uint32_t at = set->cast_count;
        while (at && set->cast[at - 1].dist > c.dist) --at;
        if (at >= kMaxCast) {
          pelvis_box(c);
          continue;
        }
        if (set->cast_count == kMaxCast) {
          pelvis_box(set->cast[kMaxCast - 1]);
        } else {
          ++set->cast_count;
          ++st->cast_peds;
        }
        for (uint32_t k = set->cast_count - 1; k > at; --k) set->cast[k] = set->cast[k - 1];
        set->cast[at] = c;
        continue;
      }
    }
    ActorPose a;
    a.id = e;
    a.model = model;
    const bool vehicle = mem.U32(e + kCastKind) == 1u;
    a.kind = vehicle ? kKindVehicle : kKindProp;
    bool ok = false;
    if (posed) {  // the root bone carries the animation
      LoadMatrix(mem, globals, a.m);
      ok = MatrixOk(a.m);
    }
    if (!ok) {
      const uint32_t mp = mem.U32(e + kEntityMatrix);
      if (GuestPtrOk(mp, 64)) {
        LoadMatrix(mem, mp, a.m);
        ok = MatrixOk(a.m);
      }
    }
    const uint32_t mi = mem.U32(kModelInfoTable + 4u * model);
    if (ok && GuestPtrOk(mi, 64)) {
      for (int k = 0; k < 3; ++k) {
        a.lo[k] = mem.F32(mi + kModelMin + 4 * k);
        a.hi[k] = mem.F32(mi + kModelMax + 4 * k);
        const float thin = 0.06f - (a.hi[k] - a.lo[k]);  // a card, a sheet of paper
        if (thin > 0.0f && thin <= 0.06f) {
          a.lo[k] -= 0.5f * thin;
          a.hi[k] += 0.5f * thin;
        }
      }
      ok = BoxOk(a.lo, a.hi);
    } else {
      ok = false;
    }
    if (!ok) {
      ++st->cast_bad;
      continue;
    }
    a.dist = range(a.m + 9);
    if (!(a.dist <= (vehicle ? kVehicleRangeM : kPedRangeM))) {
      ++st->cast_far;
      continue;
    }
    if (add_box(a)) ++st->cast_props;
  }
  // props, then vehicles and far peds, then the pools; each nearest first
  std::sort(props, props + np, [](const ActorPose& x, const ActorPose& y) {
    const bool px = x.kind == kKindProp, py = y.kind == kKindProp;
    return px != py ? px : x.dist < y.dist;
  });
  const uint32_t old = std::min(set->count, kMaxActors - np);
  st->dropped += set->count - old;
  for (uint32_t i = old; i; --i) set->a[np + i - 1] = set->a[i - 1];
  for (uint32_t i = 0; i < np; ++i) set->a[i] = props[i];
  set->count = np + old;
}

// ---------------------------------------------------------------------------------------------- the pass block --
// Same TU8 active weapon / owner / in-hand gates as WfPlacementPath.
// Sample the actual placed model here, in the camera record, so BOTH
// eyes and both hands use the same transform, never a future grip pose.
template<class Mem>
inline bool AddHeldWeapon(const Mem& mem, const float cam[3], ActorSet* set) {
  const uint32_t ped = set->player;
  if (!GuestPtrOk(ped, 664) || !(mem.U32(ped + 620) & 0x80u)) return false;
  const uint32_t obj = mem.U32(ped + 660);
  if (!GuestPtrOk(obj, 604) || mem.U32(obj + 444) != ped || (mem.U16(obj + 482) & 15u) != 11u ||
      (mem.U32(obj + 36) & 0x80000000u) || !mem.U32(obj + 600)) return false;
  const uint32_t mat = mem.U32(obj + kEntityMatrix);
  if (!GuestPtrOk(mat,64)) return false;
  ActorPose a{};
  a.id = obj;
  a.kind = kKindWeapon;
  a.model = mem.U16(obj + kEntityModel);
  const uint32_t mi = mem.U32(kModelInfoTable + 4u * a.model);
  if (!GuestPtrOk(mi,64)) return false;
  float d2 = 0;
  for (int k=0; k<3; ++k) {
    for (int col=0; col<4; ++col) a.m[3*col+k] = mem.F32(mat + 16*col + 4*k);
    const float d = a.m[9+k] - cam[k];
    d2 += d*d;
    const float lo = mem.F32(mi + kModelMin + 4*k), hi = mem.F32(mi + kModelMax + 4*k);
    if (!(hi > lo && hi-lo <= 2.2f && std::abs(hi) < 2.2f && std::abs(lo) < 2.2f)) return false;
    a.lo[k] = lo;
    a.hi[k] = hi;
  }
  if (!(d2 <= 4.f) || !MatrixOk(a.m)) return false;
  a.dist = std::sqrt(d2);
  // The fragment shader accepts the first matching volume. The compact
  // box of the gun must precede the much larger player rig.
  const uint32_t n = std::min(set->count, kMaxActors - 1);
  for (uint32_t i=n; i; --i) set->a[i] = set->a[i-1];
  set->a[0] = a;
  set->count = n+1;
  return true;
}

// One block per actor and eye (std140, xr_appsw_mv.frag `Actor`): toLocal, toPrev (column-major), rect = guest NDC
// xmin, ymin, xmax, ymax of the box's screen bound (padded, clipped at the near plane), lo / hi = the padded model box.
struct GpuActor {
  float toLocal[16];
  float toPrev[16];
  float rect[4];
  float lo[4];
  float hi[4];
};
static_assert(sizeof(GpuActor) == 176, "std140 layout of xr_appsw_mv.frag Actor");

using M4 = std::array<double, 16>;  // column-major (m[c * 4 + r]), column vectors, as AppswM4

inline M4 Mul(const M4& a, const M4& b) {
  M4 m{};
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) {
      double s = 0.0;
      for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k];
      m[c * 4 + r] = s;
    }
  return m;
}
inline bool Invert(const M4& in, M4& out) {
  double a[4][8] = {};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) a[r][c] = in[c * 4 + r];
    a[r][4 + r] = 1.0;
  }
  for (int c = 0; c < 4; ++c) {
    int p = c;
    for (int r = c + 1; r < 4; ++r)
      if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
    if (!(std::fabs(a[p][c]) > 1e-12)) return false;
    if (p != c)
      for (int k = 0; k < 8; ++k) std::swap(a[p][k], a[c][k]);
    const double d = a[c][c];
    for (int k = 0; k < 8; ++k) a[c][k] /= d;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      const double f = a[r][c];
      if (f == 0.0) continue;
      for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
    }
  }
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      out[c * 4 + r] = a[r][4 + c];
      if (!std::isfinite(out[c * 4 + r])) return false;
    }
  return true;
}
inline void Apply(const M4& m, const double v[4], double o[4]) {
  for (int r = 0; r < 4; ++r) {
    double s = 0.0;
    for (int k = 0; k < 4; ++k) s += m[k * 4 + r] * v[k];
    o[r] = s;
  }
}
// [R | p - eye]: model space -> eye-relative world (the subtraction in double, before anything is inverted).
inline M4 ModelToEyeRel(const float m[12], const double eye[3]) {
  M4 o{};
  for (int a = 0; a < 3; ++a)
    for (int r = 0; r < 3; ++r) o[a * 4 + r] = double(m[3 * a + r]);
  for (int r = 0; r < 3; ++r) o[12 + r] = double(m[9 + r]) - eye[r];
  o[15] = 1.0;
  return o;
}

constexpr float kPadM = 0.03f, kPadSteps = 0.5f, kBottomVehM = 0.06f, kBottomPedM = 0.10f;
constexpr double kMaxStepVehM = 6.0, kMaxStepPedM = 1.5, kMaxTurnDeg = 45.0;
constexpr double kStillM = 0.002, kStillCos = 0.999994;  // < 2 mm and < 0.2 deg: the camera's vectors are right

enum Result : uint8_t {
  kWritten = 0, kUnmatched, kJump, kStill, kTurn, kOffscreen, kBehind, kMath, kOverflow, kResultCount
};
inline const char* ResultName(int r) {
  static const char* const k[kResultCount] = {"written", "unmatched", "jump",  "still",   "turn",
                                              "offscreen", "behind",  "math", "overflow"};
  return r >= 0 && r < kResultCount ? k[r] : "?";
}
struct BlockStats {
  uint32_t result[kResultCount] = {};
  double max_step_m = 0.0;
  uint32_t rig = 0, rig_still = 0;  // PLAYER RIG blocks written / left to the camera (the rig did not move)
};

// PLAYER RIG (the player's body showed double while walking, as if it had no motion vectors). RDR1 never gives the
// player his entity root block: runtime/SpaceWarp.h prepareActorPair puts a synthetic actor under the eyes that rides
// the camera rig (Mprev = WfL_prev * inv(WfL_cur) * Mcur; mvPlayer / mvRig default 1). Here the player's ped was an
// ordinary root box, but the body the player SEES is not at the root: the head lock shifts the skeleton under the HMD
// (quest/vr/gta4_vr_head_lock.h ShiftGlobals, up to 75 cm) and never touches the entity matrix, so the drawn torso /
// arms / legs stood outside the box and took the vectors of a still world point.
// The rule: the set names the player's ped (ActorSet::player, the title's g_player_ped; peds in a vehicle are not in
// the set: in a car the vehicle's box covers him, as before) and his root is within kRigPedM (horizontally) of the eye
// (a cutscene / far camera: the ordinary root block). His block becomes an upright box
// under the EYE - half-width kRigHalfM, from kRigBottomM above his feet (root z + the model box's bottom) to kRigTopM
// above the eye - that moves with the rig: a point of it at world x in frame N was at rig * x in frame N-1
// (rig = WorldFromLocal(N-1) * inverse(WorldFromLocal(N)), the inverse of the pair's appSpaceDeltaPose in world
// space). A rig that did not move (step < kStillM at the eye, < 0.2 deg): no block, the camera's vectors are right.
struct RigIn {
  bool on = false;
  M4 rig{};  // world of N -> world of N-1 for a point that rides the tracking space
};
constexpr double kRigPedM = 2.0, kRigHalfM = 0.7, kRigBottomM = 0.12, kRigTopM = 0.25;
constexpr double kRigFeetMinM = 0.6, kRigFeetMaxM = 2.2, kRigFeetDefaultM = 1.6;  // the feet under the eye

// The screen rectangle (guest NDC x, y) of the model box [lo, hi] under `toClip` (model space -> clip), clipped at
// w >= wmin (RDR1 SpaceWarpActors.h boxRect: corners in front + the 12 edges' crossings of w = wmin). 0 behind, 1 in
// front, 2 clipped; rect padded by 0.02, clamped to +-4.
inline int BoxRect(const M4& toClip, const float lo[3], const float hi[3], double wmin, float rect[4]) {
  double q[8][4] = {};
  int front = 0;
  bool finite = true;
  for (int k = 0; k < 8; ++k) {
    const double p[4] = {(k & 1) ? hi[0] : lo[0], (k & 2) ? hi[1] : lo[1], (k & 4) ? hi[2] : lo[2], 1.0};
    Apply(toClip, p, q[k]);
    for (double v : q[k]) finite = finite && std::isfinite(v);
    front += q[k][3] >= wmin ? 1 : 0;
  }
  if (!finite) {
    rect[0] = rect[1] = -4.0f;
    rect[2] = rect[3] = 4.0f;
    return 2;
  }
  if (!front) return 0;
  double r0 = 1e30, r1 = 1e30, r2 = -1e30, r3 = -1e30;
  const auto add = [&](double x, double y, double w) {
    x /= w;
    y /= w;
    r0 = std::min(r0, x);
    r1 = std::min(r1, y);
    r2 = std::max(r2, x);
    r3 = std::max(r3, y);
  };
  for (int k = 0; k < 8; ++k)
    if (q[k][3] >= wmin) add(q[k][0], q[k][1], q[k][3]);
  for (int k = 0; k < 8; ++k)
    for (int bit = 1; bit < 8; bit <<= 1) {
      const int j = k | bit;
      if (j == k) continue;
      const bool fk = q[k][3] >= wmin, fj = q[j][3] >= wmin;
      if (fk == fj) continue;
      const double t = (wmin - q[k][3]) / (q[j][3] - q[k][3]);
      add(q[k][0] + t * (q[j][0] - q[k][0]), q[k][1] + t * (q[j][1] - q[k][1]), wmin);
    }
  const double pad = 0.02;
  rect[0] = float(std::clamp(r0 - pad, -4.0, 4.0));
  rect[1] = float(std::clamp(r1 - pad, -4.0, 4.0));
  rect[2] = float(std::clamp(r2 + pad, -4.0, 4.0));
  rect[3] = float(std::clamp(r3 + pad, -4.0, 4.0));
  return front == 8 ? 1 : 2;
}

// One eye of pair N: relCur / relPrev = AppswRelClip of N / N-1 (eye-relative world -> clip), eyeCur / eyePrev =
// AppswEyePos of the eye. Writes up to max_out blocks in the current set's order (nearest first); returns the count.
// count_stats: count every result (the left eye only, as RDR1's countSkips).
inline uint32_t BuildBlock(const M4& relCur, const double eyeCur[3], const M4& relPrev, const double eyePrev[3],
                           const ActorSet& cur, const ActorSet& prev, GpuActor* out, uint32_t max_out,
                           BlockStats* st, bool count_stats, const RigIn* rig = nullptr) {
  if (!cur.count || !prev.count || cur.serial == prev.serial) return 0;
  M4 invRel{};
  if (!Invert(relCur, invRel)) {
    if (count_stats) ++st->result[kMath];
    return 0;
  }
  uint32_t n = 0;
  for (uint32_t i = 0; i < cur.count && i < kMaxActors; ++i) {
    const ActorPose& a = cur.a[i];
    const auto done = [&](Result r) {
      if (count_stats) ++st->result[r];
    };
    if (rig && rig->on && a.kind == kKindPed && cur.player && a.id == cur.player) {  // PLAYER RIG
      const double hx = double(a.m[9]) - eyeCur[0], hy = double(a.m[10]) - eyeCur[1];
      if (hx * hx + hy * hy < kRigPedM * kRigPedM && std::fabs(double(a.m[11]) - eyeCur[2]) < 2.5) {
        // the rig's move at the eye (the eye point of N, where it was in N-1)
        const double e4[4] = {eyeCur[0], eyeCur[1], eyeCur[2], 1.0};
        double p4[4];
        Apply(rig->rig, e4, p4);
        const double sx = p4[0] - e4[0], sy = p4[1] - e4[1], sz = p4[2] - e4[2];
        const double rstep = std::sqrt(sx * sx + sy * sy + sz * sz);
        const double rtr = rig->rig[0] + rig->rig[5] + rig->rig[10];
        const double rcos = std::clamp((rtr - 1.0) / 2.0, -1.0, 1.0);
        if (!std::isfinite(rstep) || !(rstep <= kMaxStepPedM) || std::acos(rcos) * 57.29577951308232 > kMaxTurnDeg) {
          done(kJump);
          continue;
        }
        if (rstep < kStillM && rcos > kStillCos) {
          if (count_stats) ++st->rig_still;
          done(kStill);
          continue;
        }
        if (n >= max_out) {
          done(kOverflow);
          continue;
        }
        double feet = eyeCur[2] - (double(a.m[11]) + double(a.lo[2]));  // the eye above the feet
        if (!(feet >= kRigFeetMinM && feet <= kRigFeetMaxM)) feet = kRigFeetDefaultM;
        const float lo[3] = {float(-kRigHalfM), float(-kRigHalfM), float(kRigBottomM)};
        const float hi[3] = {float(kRigHalfM), float(kRigHalfM), float(feet + kRigTopM)};
        // model space: world axes, origin under the eye at the feet. model -> eye-relative world of N:
        M4 mc{};
        mc[0] = mc[5] = mc[10] = mc[15] = 1.0;
        mc[14] = -feet;
        // model -> world of N (origin o) -> world of N-1 (rig) -> eye-relative world of N-1
        M4 mw{};
        mw[0] = mw[5] = mw[10] = mw[15] = 1.0;
        mw[12] = eyeCur[0];
        mw[13] = eyeCur[1];
        mw[14] = eyeCur[2] - feet;
        M4 mp = Mul(rig->rig, mw);
        for (int r = 0; r < 3; ++r) mp[12 + r] -= eyePrev[r];
        M4 invMc{};
        if (!Invert(mc, invMc)) {
          done(kMath);
          continue;
        }
        float rect[4];
        const int vis = BoxRect(Mul(relCur, mc), lo, hi, 0.01, rect);
        if (vis == 0) {
          done(kBehind);
          continue;
        }
        if (rect[0] > 1.0f || rect[1] > 1.0f || rect[2] < -1.0f || rect[3] < -1.0f) {
          done(kOffscreen);
          continue;
        }
        const M4 toLocal = Mul(invMc, invRel);
        const M4 toPrev = Mul(relPrev, Mul(mp, toLocal));
        GpuActor& g = out[n];
        bool finite = true;
        for (int k = 0; k < 16; ++k) {
          g.toLocal[k] = float(toLocal[k]);
          g.toPrev[k] = float(toPrev[k]);
          finite = finite && std::isfinite(g.toLocal[k]) && std::isfinite(g.toPrev[k]);
        }
        if (!finite) {
          done(kMath);
          continue;
        }
        std::memcpy(g.rect, rect, sizeof(rect));
        for (int k = 0; k < 3; ++k) {
          g.lo[k] = lo[k];
          g.hi[k] = hi[k];
        }
        g.lo[3] = float(i);
        g.hi[3] = float(a.kind);
        if (count_stats) {
          st->max_step_m = std::max(st->max_step_m, rstep);
          ++st->rig;
        }
        done(kWritten);
        ++n;
        continue;
      }
    }
    const ActorPose* b = nullptr;
    for (uint32_t j = 0; j < prev.count && j < kMaxActors; ++j)
      if (prev.a[j].id == a.id && prev.a[j].kind == a.kind && prev.a[j].model == a.model) {
        b = &prev.a[j];
        break;
      }
    if (!b) {
      done(kUnmatched);
      continue;
    }
    const double dx = double(a.m[9]) - b->m[9], dy = double(a.m[10]) - b->m[10], dz = double(a.m[11]) - b->m[11];
    const double step = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(step <= (a.kind == kKindVehicle ? kMaxStepVehM : kMaxStepPedM))) {
      done(kJump);
      continue;
    }
    // the relative rotation Rp * Rc^T (rows of m = basis vectors): cos of its angle from the trace
    double tr = 0.0;
    for (int ax = 0; ax < 3; ++ax)
      for (int r = 0; r < 3; ++r) tr += double(b->m[3 * ax + r]) * double(a.m[3 * ax + r]);
    const double cosA = std::clamp((tr - 1.0) / 2.0, -1.0, 1.0);
    if (std::acos(cosA) * 57.29577951308232 > kMaxTurnDeg) {
      done(kTurn);
      continue;
    }
    if (step < kStillM && cosA > kStillCos) {
      done(kStill);
      continue;
    }
    if (n >= max_out) {
      done(kOverflow);
      continue;
    }
    // the padded box (model space): half a root step + kPadM on every side, the bottom raised (no road / floor)
    const bool held = a.kind == kKindWeapon || a.kind == kKindProp;
    const float pad = held ? .012f : float(kPadSteps * step) + kPadM;
    float lo[3], hi[3];
    for (int k = 0; k < 3; ++k) {
      lo[k] = a.lo[k] - pad;
      hi[k] = a.hi[k] + pad;
    }
    if (!held) lo[2] = a.lo[2] + (a.kind == kKindVehicle ? kBottomVehM : kBottomPedM);
    const M4 mc = ModelToEyeRel(a.m, eyeCur);    // model -> eye-relative world of N
    const M4 mp = ModelToEyeRel(b->m, eyePrev);  // model -> eye-relative world of N-1 (the same model point)
    M4 invMc{};
    if (!Invert(mc, invMc)) {
      done(kMath);
      continue;
    }
    float rect[4];
    const int vis = BoxRect(Mul(relCur, mc), lo, hi, 0.01, rect);
    if (vis == 0) {
      done(kBehind);
      continue;
    }
    if (rect[0] > 1.0f || rect[1] > 1.0f || rect[2] < -1.0f || rect[3] < -1.0f) {
      done(kOffscreen);
      continue;
    }
    const M4 toLocal = Mul(invMc, invRel);                  // current NDC -> model space
    const M4 toPrev = Mul(relPrev, Mul(mp, toLocal));       // current NDC -> model -> previous eye-relative -> clip
    GpuActor& g = out[n];
    bool finite = true;
    for (int k = 0; k < 16; ++k) {
      g.toLocal[k] = float(toLocal[k]);
      g.toPrev[k] = float(toPrev[k]);
      finite = finite && std::isfinite(g.toLocal[k]) && std::isfinite(g.toPrev[k]);
    }
    if (!finite) {
      done(kMath);
      continue;
    }
    std::memcpy(g.rect, rect, sizeof(rect));
    for (int k = 0; k < 3; ++k) {
      g.lo[k] = lo[k];
      g.hi[k] = hi[k];
    }
    g.lo[3] = float(i);  // rank (diagnostics)
    g.hi[3] = float(a.kind);
    if (count_stats) st->max_step_m = std::max(st->max_step_m, step);
    done(kWritten);
    ++n;
  }
  return n;
}

// The peds as one box each (the pass's parts are off: the GPU trip).
inline void CastToBoxes(ActorSet* s) {
  for (uint32_t i = 0; i < s->cast_count && s->count < kMaxActors; ++i) s->a[s->count++] = PelvisBox(s->cast[i]);
  s->cast_count = 0;
}

// The cast's parts of pair N for both eyes. rel / eye as BuildBlock. Returns the actors written; out is then complete
// (unused entries untouched). A cut between the frames is the caller's (ActorSet::scene).
inline uint32_t BuildCast(const M4& relCur, const double eyeCur[2][3], const M4& relPrev, const double eyePrev[2][3],
                          const ActorSet& cur, const ActorSet& prev, GpuCast* out, CastStats* st) {
  if (!cur.cast_count || cur.serial == prev.serial) return 0;
  M4 invRel{};
  if (!Invert(relCur, invRel)) {
    st->result[kCastMath] += cur.cast_count;
    return 0;
  }
  const double* o = eyeCur[0];
  const auto translate = [](double x, double y, double z) {
    M4 t{};
    t[0] = t[5] = t[10] = t[15] = 1.0;
    t[12] = x;
    t[13] = y;
    t[14] = z;
    return t;
  };
  M4 to_clip[2];
  for (int e = 0; e < 2; ++e) {
    const double dx = eyeCur[e][0] - o[0], dy = eyeCur[e][1] - o[1], dz = eyeCur[e][2] - o[2];
    const M4 w = Mul(translate(dx, dy, dz), invRel);
    const M4 p = Mul(relPrev, translate(o[0] - eyePrev[e][0], o[1] - eyePrev[e][1], o[2] - eyePrev[e][2]));
    to_clip[e] = Mul(relCur, translate(-dx, -dy, -dz));
    for (int k = 0; k < 16; ++k) {
      out->toWorld[e][k] = float(w[k]);
      out->toPrev[e][k] = float(p[k]);
    }
  }
  uint32_t actors = 0, parts = 0;
  for (uint32_t i = 0; i < cur.cast_count && i < kMaxCast; ++i) {
    const CastPose& a = cur.cast[i];
    const CastPose* b = nullptr;
    for (uint32_t j = 0; j < prev.cast_count && j < kMaxCast; ++j)
      if (prev.cast[j].id == a.id && prev.cast[j].layout == a.layout && prev.cast[j].model == a.model) b = &prev.cast[j];
    if (!b) {
      ++st->result[kCastNoPrev];
      continue;
    }
    Part part[kMaxParts];
    const uint32_t n = MakeParts(a, part);
    GpuCastPart* g = out->parts + parts;
    uint32_t used = 0;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    double step = 0.0;
    bool math = false;
    for (uint32_t k = 0; k < n; ++k) {
      const Part& q = part[k];
      if (!(b->mask >> q.motion & 1u)) continue;
      M4 inv{};
      if (!Invert(ModelToEyeRel(a.m[q.motion], o), inv)) {
        math = true;
        break;
      }
      const M4 d = Mul(ModelToEyeRel(b->m[q.motion], o), inv);
      GpuCastPart& t = g[used];
      double ab2 = 0.0;
      for (int r = 0; r < 3; ++r) {
        const double pa = q.a[r] - o[r], pb = q.b[r] - o[r];
        t.a[r] = float(pa);
        t.b[r] = float(pb);
        ab2 += (pb - pa) * (pb - pa);
        lo[r] = std::min(lo[r], float(std::min(pa, pb)) - q.radius);
        hi[r] = std::max(hi[r], float(std::max(pa, pb)) + q.radius);
        for (int c = 0; c < 4; ++c) {
          t.d[r][c] = float(d[c * 4 + r]);
          math = math || !std::isfinite(t.d[r][c]);
        }
      }
      t.a[3] = q.radius * q.radius;
      t.b[3] = ab2 > 1e-8 ? float(1.0 / ab2) : 0.0f;
      for (const float* e : {t.a, t.b}) {
        const double v[4] = {e[0], e[1], e[2], 1.0};
        double w[4];
        Apply(d, v, w);
        step = std::max(step, std::sqrt((w[0] - v[0]) * (w[0] - v[0]) + (w[1] - v[1]) * (w[1] - v[1]) +
                                        (w[2] - v[2]) * (w[2] - v[2])));
      }
      ++used;
    }
    if (math || !std::isfinite(step) || !used) {
      ++st->result[kCastMath];
      continue;
    }
    if (step > kMaxStepCastM) {
      ++st->result[kCastJump];
      continue;
    }
    if (step < 0.5 * kStillM) {
      ++st->result[kCastStill];
      continue;
    }
    GpuCastActor& ga = out->actors[actors];
    bool seen = false;
    for (int e = 0; e < 2; ++e) {
      const int vis = BoxRect(to_clip[e], lo, hi, 0.01, ga.rect[e]);
      const float* r = ga.rect[e];
      if (vis == 0 || r[0] > 1.0f || r[1] > 1.0f || r[2] < -1.0f || r[3] < -1.0f) {
        ga.rect[e][0] = ga.rect[e][1] = 8.0f;  // nothing of this eye
        ga.rect[e][2] = ga.rect[e][3] = -8.0f;
      } else {
        seen = true;
      }
    }
    if (!seen) {
      ++st->result[kCastOffscreen];
      continue;
    }
    float r2 = 0.0f;
    for (int k = 0; k < 3; ++k) {
      ga.sphere[k] = 0.5f * (lo[k] + hi[k]);
      r2 += 0.25f * (hi[k] - lo[k]) * (hi[k] - lo[k]);
    }
    ga.sphere[3] = r2 * 1.001f;
    ga.range[0] = float(parts);
    ga.range[1] = float(used);
    ga.range[2] = ga.range[3] = 0.0f;
    parts += used;
    ++actors;
    ++st->result[kCastWritten];
    st->parts += used;
    st->max_step_m = std::max(st->max_step_m, step);
  }
  return actors;
}

// CPU reference of the pass's cast loop (float, the shader's order): false = no part holds the pixel.
inline bool ShaderCast(const GpuCast& g, int actors, int eye, const float cur[4], float prev[4], int* claimed = nullptr) {
  const auto apply = [](const float* m, const float x[4], float o[4]) {
    for (int r = 0; r < 4; ++r) o[r] = m[r] * x[0] + m[4 + r] * x[1] + m[8 + r] * x[2] + m[12 + r] * x[3];
  };
  float w[4];
  apply(g.toWorld[eye], cur, w);
  if (!(w[3] > 1e-9f)) return false;
  const float p[3] = {w[0] / w[3], w[1] / w[3], w[2] / w[3]};
  int pick = -1;
  float best = 1e30f;
  for (int i = 0; i < actors; ++i) {
    const GpuCastActor& a = g.actors[i];
    if (cur[0] < a.rect[eye][0] || cur[1] < a.rect[eye][1] || cur[0] > a.rect[eye][2] || cur[1] > a.rect[eye][3]) continue;
    const float s[3] = {p[0] - a.sphere[0], p[1] - a.sphere[1], p[2] - a.sphere[2]};
    if (s[0] * s[0] + s[1] * s[1] + s[2] * s[2] > a.sphere[3]) continue;
    const int first = int(a.range[0]), end = first + int(a.range[1]);
    for (int k = first; k < end; ++k) {
      const GpuCastPart& t = g.parts[k];
      const float ab[3] = {t.b[0] - t.a[0], t.b[1] - t.a[1], t.b[2] - t.a[2]};
      const float ap[3] = {p[0] - t.a[0], p[1] - t.a[1], p[2] - t.a[2]};
      const float f = std::clamp((ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) * t.b[3], 0.0f, 1.0f);
      const float q[3] = {ap[0] - ab[0] * f, ap[1] - ab[1] * f, ap[2] - ab[2] * f};
      const float d2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2];
      if (d2 <= t.a[3] && d2 < best) {
        best = d2;
        pick = k;
      }
    }
  }
  if (claimed) *claimed = pick;
  if (pick < 0) return false;
  const GpuCastPart& t = g.parts[pick];
  float x[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  for (int r = 0; r < 3; ++r) x[r] = t.d[r][0] * p[0] + t.d[r][1] * p[1] + t.d[r][2] * p[2] + t.d[r][3];
  apply(g.toPrev[eye], x, prev);
  return true;
}

// CPU reference of xr_appsw_mv.frag with actor blocks, float math in the shader's order. R / Rsky = the camera's
// (AppswReprojection, as floats in the UBO), cur = (2u - 1, 1 - 2v, d, 1). claimed = the block that took the pixel
// (-1 camera / sky). Returns delta = cur - prev / prev.w (x, y, z) BEFORE the sx / sy / mvy / depth-mode mapping
// (AppswMvRef applies those the same way for both).
inline std::array<float, 3> ShaderDelta(const float R[16], const float Rsky[16], const GpuActor* blocks, int n,
                                        float u, float v, float d, float sky_d, int* claimed = nullptr) {
  const auto apply = [](const float* m, const float x[4], float o[4]) {
    for (int r = 0; r < 4; ++r) {
      float s = 0.0f;
      for (int k = 0; k < 4; ++k) s += m[k * 4 + r] * x[k];
      o[r] = s;
    }
  };
  const float cur[4] = {2.0f * u - 1.0f, 1.0f - 2.0f * v, d, 1.0f};
  float prev[4];
  const bool sky = d <= sky_d;
  apply(sky ? Rsky : R, cur, prev);
  if (claimed) *claimed = -1;
  if (!sky) {
    for (int i = 0; i < n; ++i) {
      const GpuActor& a = blocks[i];
      if (cur[0] < a.rect[0] || cur[1] < a.rect[1] || cur[0] > a.rect[2] || cur[1] > a.rect[3]) continue;
      float l[4];
      apply(a.toLocal, cur, l);
      if (!(l[3] > 1e-9f)) continue;
      const float px = l[0] / l[3], py = l[1] / l[3], pz = l[2] / l[3];
      if (px < a.lo[0] || py < a.lo[1] || pz < a.lo[2] || px > a.hi[0] || py > a.hi[1] || pz > a.hi[2]) continue;
      apply(a.toPrev, cur, prev);
      if (claimed) *claimed = i;
      break;
    }
  }
  if (!(prev[3] > 1e-6f)) return {0.0f, 0.0f, 0.0f};
  return {cur[0] - prev[0] / prev[3], cur[1] - prev[1] / prev[3], cur[2] - prev[2] / prev[3]};
}

// ---------------------------------------------------------------------------------------------- props --
// debug.gta4.xr_appsw_actors (hot, 1 Hz; SPACEWARP ON RDR1 with the prop empty = "1", xr_sw_menu_logic.h): "1" = on;
// unset / "0" / anything else = off (camera-only vectors, today exactly).
inline bool ParseActors(const char* text) { return text && text[0] == '1' && !text[1]; }

// The actor pass's own GPU trip (GPU hang safety; before P2's own AppswGpuGuard, 2 ms x 3 / 20 ms, would take the
// whole P2 down): kTripMs x kTripConsecutive passes with actors in a row, or one over kTripHardMs -> actors off for
// the session (camera vectors stay).
struct ActorGpuTrip {
  static constexpr double kTripMs = 1.5, kTripHardMs = 6.0;
  static constexpr int kTripConsecutive = 3;
  int slow = 0;
  bool tripped = false;
  // ms = the pass's GPU time, blocks = actor blocks it had (both eyes). true = tripped now.
  bool Sample(double ms, uint32_t blocks) {
    if (tripped || !blocks) return false;
    if (ms > kTripHardMs) {
      tripped = true;
      return true;
    }
    slow = ms > kTripMs ? slow + 1 : 0;
    if (slow >= kTripConsecutive) tripped = true;
    return tripped;
  }
};

}  // namespace quest_actors
