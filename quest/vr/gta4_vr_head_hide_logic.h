// HEAD-HIDE FULL: pure logic of the head collapse at the CONSUMER of the player's skeleton, the grmMatrixSet update
// sub_828CB038 (the RDR1 hook C site: native/src/vr/VrBody.h matrixSetHook). No guest memory here: the hook
// (gta4_vr_head_hide.cpp) passes loaders.
//
// Why the consumer: the HideHead collapses the skeleton's world matrices once, right after sub_828D5060; any writer
// between that and the matrix-set build (head look-at sub_823552D0 -> PartialUpdate(neck) sub_828D5D90, the torso and
// roll solvers, frag copies, a stale player-skeleton pointer) brings the full head back for that frame: the eyes, teeth
// and hair shell seen from inside the head. RDR1 collapses only inside the matrix-set build, after every writer.
//
// GTA IV adaptation (thread-safe form of RDR1's collapseAround): sub_828CB038 copies each bone's 64-byte matrix
// (rows a, b, c, d; world space, row vectors: v' = v.x a + v.y b + v.z c + d) from a SOURCE buffer r30 into the set as
// 48-byte entries at set + 32 + 48 i: three float4 rows r = x, y, z holding (a_r, b_r, c_r, d_r - s_r), where s = bone
// 0's position in that source buffer (generated/gta4_recomp.71.cpp:4591-4592 r9 = r30 + 48, :4978-4979 r7 = r30 + 48),
// whatever r6 is. The float4 at set + 16 equals s only when r6 != 0 (4553-4554 r11 = r30 + 48); with r6 == 0 it is a
// constant from 0x831AB670 (4557-4567) and s is stored nowhere (r30 is a stack temp on the skin and flag paths).
// Collapsing the world transform about the neck P with eps (RDR1 CollapseAbout: axes * eps, d -> P + (d - P) eps) is,
// per output row r with q = P_r - s_r:
//   (a_r, b_r, c_r) *= eps,   w -> q + eps (w - q).
// Where q comes from (ChoosePivotSource):
//   r5 == 0: the source is the skeleton's globals (4537-4546, loc_828CB0E8) or the flag path sub_828D5A58 (32925; it
//     copies the d row, +48, unchanged and only rotates the axes), so the neck's OWN entry already holds q = d_neck - s
//     in its w
//     values: q is read from the set the original just wrote - no offset, no second read of the bone buffer, exact for
//     r6 == 0 and r6 != 0;
//   r5 != 0 (skin, sub_828D55C0): the entry's d is a skin translation, not the neck, so q = P - (set + 16) with P = the
//     neck in the bone buffer the original reads (read before AND after the build, must be bit-equal, else refused);
//     r6 == 0 -> s unknown -> refused (kNoOffset).
// Applied AFTER the original build on its output; the skeleton itself is not touched here (the old HideHead still
// collapses the skeleton's globals on both paths: OldPathCollapses). Equally valid when the set holds skin matrices
// (skin = bind^-1 * global: the same world post-multiply), and bone-attached props read through sub_828CAF58 get the
// collapsed transform too.
#pragma once

#include <cmath>
#include <cstdint>

namespace gta4_vr_head_hide {

constexpr float kEps = 1e-3f;          // RDR1 VrBody.h Config collapseEps (= head::kCollapseEps)
constexpr int kMaxCollapse = 64;       // RDR1 VrBody.h maxCollapse
constexpr int kMaxFallbackSpan = 48;   // the HideHead limit for [neck, clavicle)
constexpr float kFallbackFarM = 0.4f;  // the HideHead "not a head bone" distance (fallback range only)
constexpr float kPivotSaneM = 0.6f;    // neck -> head distance above which the buffer is not the player's world pose
constexpr float kStaleNearM = 2.0f;    // stale-pointer skeleton with Niko's data: its neck within this of his last head

// Collapse one 48-byte output entry (three rows of four floats) about the pivot q = P - s (per output row).
inline void CollapseEntryQ(float rows[12], const float q[3], float eps = kEps) {
  for (int r = 0; r < 3; ++r) {
    float* row = rows + 4 * r;
    row[0] *= eps;
    row[1] *= eps;
    row[2] *= eps;
    row[3] = q[r] + eps * (row[3] - q[r]);
  }
}
// The same about P (world) with the source offset s (here o): q = P - o.
inline void CollapseEntry(float rows[12], const float P[3], const float o[3], float eps = kEps) {
  const float q[3] = {P[0] - o[0], P[1] - o[1], P[2] - o[2]};
  CollapseEntryQ(rows, q, eps);
}
// q (and the bone's position relative to s) of a plain / flag-path entry (r5 == 0): its w values, d - s.
inline void QFromEntry(const float rows[12], float q[3]) {
  for (int r = 0; r < 3; ++r) q[r] = rows[4 * r + 3];
}
// Where the hook takes q from (skin = r5 != 0, offset_stored = r6 != 0).
enum PivotSource : int { kQFromNeckEntry = 0, kQFromBufferMinusOffset = 1, kQUnknown = 2 };
inline PivotSource ChoosePivotSource(bool skin, bool offset_stored) {
  if (!skin) return kQFromNeckEntry;
  return offset_stored ? kQFromBufferMinusOffset : kQUnknown;
}

// Which bones to collapse. Preferred: the neck subtree [first, end) published by the cheats tick (RDR1 range rule,
// gta4_vr_body_logic.h head::ResolveHeadSubtree; no distance filter, as RDR1). Fallback when that is not valid: the
// range [neck, clavicle) with its 0.4 m per-bone filter.
struct Range {
  int first = -1, end = -1;
  bool subtree = false;   // true: published neck subtree, false: [neck, clavicle) fallback
  bool far_filter = false;
  bool valid() const { return first >= 0 && end > first; }
};
inline Range ChooseRange(int sub_first, int sub_end, int neck, int head, int clavicle, int bone_count) {
  Range r;
  if (sub_first >= 0 && sub_end > sub_first && sub_end - sub_first <= kMaxCollapse && sub_end <= bone_count &&
      (neck < 0 || sub_first == neck)) {
    r.first = sub_first;
    r.end = sub_end;
    r.subtree = true;
    return r;
  }
  if (neck >= 0 && head > neck && clavicle > head && clavicle - neck <= kMaxFallbackSpan && clavicle <= bone_count) {
    r.first = neck;
    r.end = clavicle;
    r.far_filter = true;
  }
  return r;
}

// The gate, in order. Every refusal leaves the set as the game built it (the old skeleton collapse still applies).
enum Verdict : int {
  kApply = 0,
  kOff,             // menu path OLD, or HIDE HEAD off
  kNotFirstPerson,  // third-person view
  kExternal,        // gta4_vr::ExternalView(): knock-down / ejection camera, the head is drawn
  kNoRange,         // neither the subtree nor the fallback range is valid
  kBadSet,          // set pointer / bone count / range beyond the set or the skeleton, no bone buffer
  kNoOffset,        // skin set built with r6 == 0: the source offset s is stored nowhere (kQUnknown)
  kBadPivot,        // the neck / head positions are not finite or not a head (> 0.6 m apart)
  kPivotMoved,      // skin set: the neck / head in the bone buffer changed across the build (another frame's pose)
  kStaleFar,        // stale-pointer skeleton: its neck is not near the player's last head (another ped with Niko's data)
  kVerdicts
};
struct Inputs {
  bool enabled = false, first_person = false, external = false;
  Range range;
  uint32_t set = 0, skeleton_bones = 0, set_bones = 0;
  PivotSource source = kQFromNeckEntry;
  float neck[3] = {0, 0, 0}, head[3] = {0, 0, 0};  // one space for both (their difference is a world distance)
  bool head_known = false;   // the head bone is inside the skeleton (pivot sanity)
  bool pivot_moved = false;  // skin source: the pre / post build reads differ
  bool stale = false;        // the call came with another skeleton pointer carrying the player's crSkeletonData
  float stale_neck_world[3] = {0, 0, 0}, player_head_world[3] = {0, 0, 0};
  bool player_head_known = false;
};
inline bool Finite3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
inline float Dist(const float a[3], const float b[3]) {
  const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
  return std::sqrt(x * x + y * y + z * z);
}
inline Verdict Decide(const Inputs& in) {
  if (!in.enabled) return kOff;
  if (!in.first_person) return kNotFirstPerson;
  if (in.external) return kExternal;
  if (!in.range.valid()) return kNoRange;
  if (!in.set || in.set_bones == 0 || uint32_t(in.range.end) > in.set_bones ||
      uint32_t(in.range.end) > in.skeleton_bones)
    return kBadSet;
  if (in.source == kQUnknown) return kNoOffset;
  if (!Finite3(in.neck) || (in.head_known && (!Finite3(in.head) || Dist(in.neck, in.head) > kPivotSaneM)))
    return kBadPivot;
  if (in.pivot_moved) return kPivotMoved;
  if (in.stale && (!in.player_head_known || !Finite3(in.stale_neck_world) || !Finite3(in.player_head_world) ||
                   Dist(in.stale_neck_world, in.player_head_world) > kStaleNearM))
    return kStaleFar;
  return kApply;
}
inline const char* VerdictName(int v) {
  static const char* const kNames[kVerdicts] = {"apply",  "off",      "third",    "external", "norange",
                                                "badset", "nooffset", "badpivot", "moved",    "stalefar"};
  return v >= 0 && v < kVerdicts ? kNames[v] : "?";
}

// Collapse [range) of a set about q. LoadRows(i, float[12]) / StoreRows(i, const float[12]) access entry i;
// BonePos(i, float[3]) gives bone i's position in the space of P (only used by the fallback range's 0.4 m filter).
// Returns the number of entries collapsed.
template <class LoadRows, class StoreRows, class BonePos>
inline int CollapseSetQ(const Range& range, const float P[3], const float q[3], LoadRows&& load, StoreRows&& store,
                        BonePos&& bone_pos, float eps = kEps) {
  if (!range.valid()) return 0;
  int n = 0;
  for (int i = range.first; i < range.end; ++i) {
    if (range.far_filter) {
      float p[3];
      bone_pos(i, p);
      if (!Finite3(p) || Dist(p, P) > kFallbackFarM) continue;  // rule: not a head bone after all
    }
    float rows[12];
    load(i, rows);
    CollapseEntryQ(rows, q, eps);
    store(i, rows);
    ++n;
  }
  return n;
}
template <class LoadRows, class StoreRows, class BonePos>
inline int CollapseSet(const Range& range, const float P[3], const float o[3], LoadRows&& load, StoreRows&& store,
                       BonePos&& bone_pos, float eps = kEps) {
  const float q[3] = {P[0] - o[0], P[1] - o[1], P[2] - o[2]};
  return CollapseSetQ(range, P, q, load, store, bone_pos, eps);
}

// The old HideHead (skeleton collapse after sub_828D5060). It runs on BOTH paths, so whatever reads head bones from the
// skeleton's own globals (hat / glasses props through sub_821BFB10, head-attached effects) stays collapsed; path 1
// collapses the set on top of it. Never in the external view. With the view mode 0 this is the condition (first person
// && HIDE HEAD).
inline bool OldPathCollapses(bool hide_head_on, bool first_person, bool external) {
  return hide_head_on && first_person && !external;
}

// The effective path: debug.gta4.head_hide_path "0" / "1" overrides the menu key head_hide_path (unattended smoke);
// anything else or unset = the menu value.
inline int EffectivePath(int menu_value, const char* prop) {
  if (prop && (prop[0] == '0' || prop[0] == '1') && prop[1] == 0) return prop[0] - '0';
  return menu_value == 1 ? 1 : 0;
}

}  // namespace gta4_vr_head_hide
