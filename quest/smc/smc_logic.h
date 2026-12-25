// SMALL OBJECTS: the pure part of the RDR1 small-object cull port. Std only, no guest memory: host tests
// quest/smc/tests/smc_tests.cpp.
//
// RDR1 reference: native/src/engine/SmallObjectCull.h projected size = bounding-sphere DIAMETER in eye pixels = 2r/d *
//   |P11| * eyeHeight/2; skipped when below the threshold (menu SMALL OBJECTS, default 16, values {0,2,4,8,16,24,32});
//   creatures never; object glows / props near creatures kept.
// GTA IV differs in where the decision is taken: not per draw on the render thread, but in the title's visibility scan
// (sub_821D6DD0 -> sub_823B20B0 -> sub_828BD310), so a culled entity leaves the draw lists of that phase before any
// draw command exists (title, worker, recorder all skip it). The title side (smc_title.inc) reads the entity fields and
// fills Facts; everything that decides is here.
//
// Classes:
//   candidates  entity type 1 (building: static map props) / 4 (CObject) / 5 (dummy object), model type 1 (base)
//   exempt      type      any other entity type: 2 vehicle, 3 ped (the player too), 0 / 6-15 unknown
//               fx        e+40 & 0x0C000000 (2dfx light / particle / effect list) or e+36 & 0x100: lamps, anything lit
//               lodc      e+76 != 0: has a LOD parent (B1: the parent counts its drawn children, a culled child would
//                         change which LOD level shows)
//               lodp      u8 e+97 != 0: a LOD parent (B1: culling it leaves a hole where the children are out of range)
//               swap      e+40 & 0x1000: LOD parent/child swap state (B1)
//               model     model info type != 1: 2 MLO, 3 time object (lit windows at night), 4 weapon (weapon pickups,
//                         held weapons), 5 vehicle, 6 ped, unknown (B4)
//               attached  type 4 with u16 e+482 & 0xF >= 2 (held / attached props, the RDR1 hat lesson)
//               big       radius > rmax (default 3 m; B1 skyline: a large distant building is small by design)
//               near      type 4 / 5 nearer than near_m (default 40 m; B4: health / armour pickups, flying rats,
//                         mission objects have no known flag: a 0.3-0.6 m object is under 16 px from ~20 m)
// Hysteresis (B3): the band [T, hyst*T) keeps an entity culled when the table says it was culled in the same group
// within the last `hold` presents. The table is keyed by entity + group, stamped with the present counter, so a
// reflection scanned every 3-4 frames still finds its stamp (hold default 8 presents), and a stamp read in the middle
// of a scan that overlaps the present only moves the window by one.
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace quest_smc {

// RDR1 runtime/GraphicsSettings.h:128 smallObjectsValues; the menu row and the property use the same values.
inline constexpr std::array<uint32_t, 7> kPxValues{0, 2, 4, 8, 16, 24, 32};
inline constexpr uint32_t kDefaultPx = 16;  // RDR1 GraphicsSettings.h:76
inline bool ValidPx(int px) {
  for (uint32_t v : kPxValues)
    if (int(v) == px) return true;
  return false;
}
inline int PxIndex(int px) {
  for (size_t i = 0; i < kPxValues.size(); ++i)
    if (int(kPxValues[i]) == px) return int(i);
  return -1;
}

// ---- projection (RDR1 SmallObjectCull::projectedPx) -----------------------------------------------------------------
// focal in px per tan unit: |P11| * eye height / 2 (eye 1440x1488, P11 ~0.70 -> ~521 px/rad / "taa: cam detail"). Not
// finite / not positive -> 0 (the caller treats 0 as "no focal": nothing culled).
inline float Focal(float p11, float height_px) {
  const float f = std::fabs(p11) * height_px * 0.5f;
  return std::isfinite(f) && f > 0.0f ? f : 0.0f;
}
inline constexpr float kFallbackFocal = 521.0f;  // 1488 / 2 / 1.428 (A6 design section 2)
// Sphere diameter in px seen from `cam`. Inside (or on) the sphere = +inf (never small), as RDR1.
inline float ProjectedPx(const float c[3], float radius, const float cam[3], float focal) {
  const float dx = c[0] - cam[0], dy = c[1] - cam[1], dz = c[2] - cam[2];
  const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (!(d > radius)) return INFINITY;
  return 2.0f * radius / d * focal;
}
inline float Distance(const float c[3], const float cam[3]) {
  const float dx = c[0] - cam[0], dy = c[1] - cam[1], dz = c[2] - cam[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}
inline bool SaneSphere(const float c[3], float radius) {
  return std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]) && std::isfinite(radius) &&
         radius > 0.0f && radius < 1.0e5f;
}

// ---- phase groups -----------------------------------------------------------------------------------------------------
enum Group : uint32_t { kEye = 0, kWater = 1, kEnv = 2, kOther = 3, kGroups = 4 };
inline constexpr const char* kGroupNames[kGroups] = {"eye", "refl", "env", "other"};
// Retail phase id -> group (QuestSizePhaseGroup): 31 scene (VR union eye frustum), 17 water reflection, 19 environment
// reflection, any other perspective phase.
inline uint32_t GroupOfPhase(uint32_t phase_id) {
  switch (phase_id) {
    case 31: return kEye;
    case 17: return kWater;
    case 19: return kEnv;
    default: return kOther;
  }
}
inline constexpr uint32_t kDefaultGroupMask = (1u << kEye) | (1u << kWater);  // p19's viewport looked wrong

// ---- classes ------------------------------------------------------------------------------------------------------------
enum Exempt : uint32_t {
  kCandidate = 0,
  kExType,
  kExFx,
  kExFx36,
  kExLodChild,
  kExLodParent,
  kExSwap,
  kExModel,
  kExAttached,
  kExBig,
  kExNear,
  kExCount
};
inline constexpr const char* kExemptNames[kExCount] = {"cand", "type", "fx",  "fx36", "lodc", "lodp",
                                                       "swap", "model", "att", "big",  "near"};

struct Facts {
  uint32_t type = 0;        // (e+40 >> 22) & 0xF
  uint32_t flags36 = 0;     // u32 e+36
  uint32_t flags40 = 0;     // u32 e+40
  uint32_t lod_parent = 0;  // u32 e+76
  uint32_t lod_children = 0;  // u8 e+97
  uint32_t attach = 0;      // u16 e+482 & 0xF (read for type 4 only)
  int model_type = -1;      // model info vcall +12 (1 base 2 MLO 3 time 4 weapon 5 vehicle 6 ped), -1 unknown
};
struct Params {
  float rmax = 3.0f;     // m
  float near_m = 40.0f;  // m, types 4 / 5
  bool cull_lod_child = false;  // relax bit 0: an entity with a LOD parent (e+76) may be culled
  bool cull_fx36 = false;       // relax bit 2: e+36 0x100 alone (no 2dfx bit in e+40) may be culled
};
// gta4_quest_small_cull_relax / debug.gta4.small_cull_relax (after: of ~55 small objects per eye per frame, fx ~18,
// lodc ~17, big ~14 were exempt): bit 0 lodc, bit 1 big (no radius cap), bit 2 fx36. The 2dfx bit (e+40 0x08000000:
// lights / effects; 0x04000000 = already in the effects list, set only with it) and the classes ped / vehicle /
// attached / weapon / near are never relaxed.
inline constexpr uint32_t kRelaxLodChild = 1, kRelaxBig = 2, kRelaxFx36 = 4, kRelaxMask = 7;
inline Params Relaxed(Params p, uint32_t bits) {
  if (bits & kRelaxLodChild) p.cull_lod_child = true;
  if (bits & kRelaxBig) p.rmax = INFINITY;
  if (bits & kRelaxFx36) p.cull_fx36 = true;
  return p;
}
inline constexpr uint32_t kTypeBuilding = 1, kTypeObject = 4, kTypeDummy = 5;
inline constexpr uint32_t kFxFlags40 = 0x0C000000u, kFxFlags36 = 0x100u, kSwapFlags40 = 0x1000u;

inline bool CandidateType(uint32_t type) {
  return type == kTypeBuilding || type == kTypeObject || type == kTypeDummy;
}
// The class of an entity the size test found small. Order = the cheapest / most certain reason first; the census
// counts the first reason only.
inline Exempt Classify(const Facts& f, float radius, float distance, const Params& p) {
  if (!CandidateType(f.type)) return kExType;
  if (f.flags40 & kFxFlags40) return kExFx;
  if ((f.flags36 & kFxFlags36) && !p.cull_fx36) return kExFx36;
  if (f.lod_parent && !p.cull_lod_child) return kExLodChild;
  if (f.lod_children) return kExLodParent;
  if (f.flags40 & kSwapFlags40) return kExSwap;
  if (f.model_type != 1) return kExModel;
  if (f.type == kTypeObject && f.attach >= 2) return kExAttached;
  if (!(radius <= p.rmax)) return kExBig;
  if (f.type != kTypeBuilding && !(distance >= p.near_m)) return kExNear;
  return kCandidate;
}

// Decode a model-info type getter "li r3,N ; blr" (the common form of a constant virtual); -1 = not that form.
inline int DecodeConstGetter(uint32_t insn0, uint32_t insn1) {
  if ((insn0 & 0xFFFF0000u) != 0x38600000u || insn1 != 0x4E800020u) return -1;
  const int16_t v = int16_t(insn0 & 0xFFFFu);
  return v >= 0 && v < 64 ? v : -1;
}

// ---- hysteresis table ---------------------------------------------------------------------------------------------------
// 4096 slots, written by the scan job threads: one atomic word each. word = entity << 32 | stamp << 2 | group,
// stamp = present counter (30 bits). A collision overwrites (at worst one extra pop).
inline constexpr uint32_t kSlots = 4096;
inline uint32_t SlotOf(uint32_t entity, uint32_t group) {
  uint32_t h = (entity >> 4) * 0x9E3779B1u ^ (group * 0x85EBCA6Bu);
  return (h ^ (h >> 15)) & (kSlots - 1);
}
inline uint64_t Pack(uint32_t entity, uint32_t group, uint32_t stamp) {
  return (uint64_t(entity) << 32) | (uint64_t(stamp & 0x3FFFFFFFu) << 2) | (group & 3u);
}
struct Hyst {
  std::array<std::atomic<uint64_t>, kSlots> slot{};
  // culled in `group` within the last `hold` presents (stamp distance mod 2^30)
  bool Recent(uint32_t entity, uint32_t group, uint32_t now, uint32_t hold) const {
    const uint64_t w = slot[SlotOf(entity, group)].load(std::memory_order_relaxed);
    if (uint32_t(w >> 32) != entity || (w & 3u) != (group & 3u) || !entity) return false;
    const uint32_t stamp = uint32_t(w >> 2) & 0x3FFFFFFFu;
    return ((now - stamp) & 0x3FFFFFFFu) <= hold;
  }
  void Mark(uint32_t entity, uint32_t group, uint32_t now) {
    slot[SlotOf(entity, group)].store(Pack(entity, group, now), std::memory_order_relaxed);
  }
  void Clear() {
    for (auto& s : slot) s.store(0, std::memory_order_relaxed);
  }
};

// The size decision: below T = small; in [T, hyst*T) = small only when held (culled recently in this group).
enum Size : uint32_t { kBig = 0, kSmall = 1, kHeld = 2 };
inline Size SizeDecision(float px, float threshold, float hyst, bool recent) {
  if (!(threshold > 0.0f)) return kBig;
  if (px < threshold) return kSmall;
  if (recent && px < threshold * (hyst > 1.0f ? hyst : 1.0f)) return kHeld;
  return kBig;
}

// ---- report buckets -----------------------------------------------------------------------------------------------------
inline constexpr uint32_t kPxBuckets = 7;  // <4 / 4-8 / 8-12 / 12-16 / 16-20 / 20-24 / 24-32+
inline uint32_t PxBucket(float px) {
  return px < 4 ? 0 : px < 8 ? 1 : px < 12 ? 2 : px < 16 ? 3 : px < 20 ? 4 : px < 24 ? 5 : 6;
}
inline constexpr uint32_t kDistBuckets = 5;  // <25 / 25-50 / 50-100 / 100-200 / >=200 m
inline uint32_t DistBucket(float d) { return d < 25 ? 0 : d < 50 ? 1 : d < 100 ? 2 : d < 200 ? 3 : 4; }

}  // namespace quest_smc
