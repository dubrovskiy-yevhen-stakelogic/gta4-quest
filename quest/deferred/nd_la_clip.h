#pragma once
// R2 N5: where the mesh of a vs1 light volume can lie in clip space (NdLaClipOfVs1, moved here unchanged from
// quest/deferred/nd_la.inc apart from the point-path k), and the proof that a point lamp's unit vector u has |u| <=
// kNdLaPointUBound (the fp32 model of vs1's normalisation, the per-vertex domain and the vertex-buffer check the
// renderer runs before it uses the tight k).
// std only; host test quest/n5/tests/n5_clipk_test.cpp (run by quest/n5/tests/run_n5_tests.sh).
//
// Decoded deferred_lighting_vs1_A97B1F043F720396:
//   P = c209.xyz + s * u,  s = 0.662 * c212.x * c213.x   (cases 15 / 16: _719 = c212.x * c213.x, _737 = 0.662 * _719,
//                                                          _754 = s * u, _770 = _754 + c209),
//   clip = P.x c8 + P.y c9 + P.z c10 + c11, then y = -y and xy += shared552 * w, then the eye patch (m = I, o.xy only).
// u: c208.x == 4 -> case 10 (cone, procedural), c208.x == 2 -> cases 2..7 (cone), else case 8 (THE POINT PATH):
//   d = (x*x + y*y) + 0  (case 0, `precise` adds),  d = z*z + d  (case 8, `precise` add),
//   r = clamp(inversesqrt(abs(d)), -FLT_MAX, FLT_MAX),  u = r * (x, y, z)    (x, y, z = vertex input location 0)
// i.e. u = normalize(v) for v != 0 and u = 0 for v = 0 (inversesqrt(0) = inf, clamped to FLT_MAX, times 0 = 0). So |u|
// does not depend on the mesh's size: the mesh enters only through the domain below.
//
// THE BOUND (point path). eps = 2^-24. Vulkan: + and * correctly rounded (NoContraction on the adds; a driver that
// fuses anyway only lowers the error), inversesqrt within 2 ULP. For v in the DOMAIN (all three components finite,
// and either every component is +-0, or 2^-40 <= max|c| <= 2^60):
//   d = |v|^2 (1 + t), |t| <= 3 eps + 3 * 2^-126 / |v|^2 <= 3.001 eps (the underflow of a component < 2^-63 loses at
//       most 2^-126 absolute, whether flushed or not; |v|^2 >= 2^-80; no overflow: 3 * 2^120 < 2^128),
//   r = d^-1/2 (1 + q), |q| <= 2 ULP <= 2^-22 = 4 eps,  u_i = r v_i (1 + e_i), |e_i| <= eps (a flushed tiny u_i only
//   shrinks |u|),
//   |u| <= r (1 + eps) |v| <= (1 - 3.001 eps)^-1/2 (1 + 4 eps) (1 + eps) <= 1 + 6.6 eps < 1 + 2^-21 = kNdLaPointUBound.
// v = 0 gives u = 0. Outside the domain (a non-finite component, or a tiny non-zero vector whose d underflows: then
// r ~ FLT_MAX and |u| can be ~1e19) NO bound holds - the old k = 2 did not hold there either. NdLaMeshCheckBE proves the
// domain AND the model's worst case (every evaluation order, fused or not, inversesqrt -2..+2 ULP, squares under 2^-126
// flushed or kept) for every vertex record of a vertex buffer, so the renderer uses the tight k only on a mesh it checked.
//
// kNdLaPointKTight = 1 + 1e-5: the k the N5 plan uses on a checked mesh (gta4_quest_n5_clip_k, default; 2 = the old
// bound = the control). Margin: 1e-5 against the model's 6.6 eps = 3.9e-7 (x25); NdLaClipOfVs1's radius adds its own
// 1e-5 (|c209| + s k) + 1 mm for P = c209 + s u in fp32 and s itself.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace quest_ndla {

inline constexpr double kNdLaPointKLegacy = 2.0;           // the earlier point-path k (and the control)
inline constexpr double kNdLaPointUBound = 1.0 + 0x1p-21;  // proven max |u| on the point path (domain above)
inline constexpr double kNdLaPointKTight = 1.00001;        // = gta4_quest_n5_clip_k's default literal (n5_cvars.inc)
static_assert(kNdLaPointKTight > kNdLaPointUBound && kNdLaPointKTight < kNdLaPointKLegacy, "tight k");
inline constexpr float kNdLaDomainMin = 0x1p-40f, kNdLaDomainMax = 0x1p60f;

struct NdLaClip {
  bool ok = false;          // registers finite: the bound below holds
  bool low_safe = false;    // every point of the mesh has z_ndc >= kNdLaClipMargin (z >= m w)
  bool high_safe = false;   // ... and z_ndc <= 1 - kNdLaClipMargin
  float type = 0;
  double s = 0, k = 0, radius = 0, w_centre = 0, g_min = 0, g_slack = 0, h_min = 0, h_slack = 0;
};
inline constexpr double kNdLaClipMargin = 1e-6;  // NDC; >> the interpolation error of a fragment depth

// u from the mesh vertex: c208.x not in {2, 4}: the normalised input (|u| <= kNdLaPointUBound on the domain, 0 for a
// zero input); types 2 / 4 (cone paths): cos * c210 + k * (x' * c211 + y' * (c211 x c210)) with |cos|, |x'|, |y'| <= 1
// and k = c213.x or 1, or the axis fallback (0 or 1) * c210. The right eye adds an xy offset only (stereo_tape.cpp
// UpdateRightMatrix: o.z = o.w = 0, m = I), so z and w, and with them the clip-space depth range, are the same in both
// eyes. point_k: the |u| bound of the point path - kNdLaPointKLegacy (2: the earlier bound, nd_la.inc's L-a and N5's
// control) or a value >= kNdLaPointUBound that the caller has proven for this mesh (N5: NdLaMeshCheckBE). Values below
// kNdLaPointUBound are raised to it (never a bound below the proof). The cone paths keep 2 x their bound.
inline NdLaClip NdLaClipOfVs1(const float c8_11[16], const float c208_215[32], double point_k = kNdLaPointKLegacy) {
  NdLaClip r;
  const auto reg = [&](uint32_t index) { return c208_215 + (index - 208) * 4; };
  r.type = reg(208)[0];
  const bool cone = r.type == 2.0f || r.type == 4.0f;
  const auto finite = [](const float* v, int n) {
    for (int i = 0; i < n; ++i)
      if (!std::isfinite(v[i])) return false;
    return true;
  };
  if (!finite(c8_11, 16) || !finite(reg(208), 1) || !finite(reg(209), 3) ||
      !finite(reg(212), 1) || !finite(reg(213), 1) ||
      (cone && (!finite(reg(210), 3) || !finite(reg(211), 3))))
    return r;
  if (!(point_k == point_k)) point_k = kNdLaPointKLegacy;  // (NaN: the old bound)
  const auto norm3 = [](double x, double y, double z) { return std::sqrt(x * x + y * y + z * z); };
  // |u| bound: cone paths |c210| + k |c211| (1 + |c210|) (|c211 x c210| <= |c211| |c210|), times 2 for fp32 rounding
  // and the small-|xy| edge of the parametrisation; the point path point_k (2 before).
  if (cone) {
    const double a = norm3(reg(210)[0], reg(210)[1], reg(210)[2]);
    const double b = norm3(reg(211)[0], reg(211)[1], reg(211)[2]);
    const double k = std::max(1.0, std::fabs(double(reg(213)[0])));
    r.k = 2.0 * std::max(1.0, a + k * b * (1.0 + a));
  } else {
    r.k = std::max(point_k, kNdLaPointUBound);
  }
  r.s = std::fabs(double(0.662f) * double(reg(212)[0]) * double(reg(213)[0]));
  const double c[3] = {reg(209)[0], reg(209)[1], reg(209)[2]};
  const double c_norm = norm3(c[0], c[1], c[2]);
  // + fp32 position error (P is c209 + s u in floats) and 1 mm.
  r.radius = r.s * r.k + 1e-5 * (c_norm + r.s * r.k) + 1e-3;
  // Row-vector WVP: clip_j = P.x c8.j + P.y c9.j + P.z c10.j + c11.j.
  const double zc[3] = {c8_11[2], c8_11[6], c8_11[10]}, z0 = c8_11[14];
  const double wc[3] = {c8_11[3], c8_11[7], c8_11[11]}, w0 = c8_11[15];
  const double m = kNdLaClipMargin;
  // g = z - m w >= 0 <=> z_ndc >= m (w > 0); h = (1 - m) w - z >= 0 <=> z_ndc <= 1 - m. Both
  // affine in P: their minimum over the ball |P - c| <= radius is value(c) - radius |grad|.
  // Together they also give w > 0 on the whole ball.
  double g_c = z0 - m * w0, h_c = (1.0 - m) * w0 - z0, g_grad[3], h_grad[3];
  double sum_z = std::fabs(z0), sum_w = std::fabs(w0);
  for (int i = 0; i < 3; ++i) {
    g_grad[i] = zc[i] - m * wc[i];
    h_grad[i] = (1.0 - m) * wc[i] - zc[i];
    g_c += c[i] * g_grad[i];
    h_c += c[i] * h_grad[i];
    sum_z += (std::fabs(c[i]) + r.radius) * std::fabs(zc[i]);
    sum_w += (std::fabs(c[i]) + r.radius) * std::fabs(wc[i]);
    r.w_centre += c[i] * wc[i];
  }
  r.w_centre += w0;
  r.g_min = g_c - r.radius * norm3(g_grad[0], g_grad[1], g_grad[2]);
  r.h_min = h_c - r.radius * norm3(h_grad[0], h_grad[1], h_grad[2]);
  // fp32 evaluation of z and w on the GPU: <= a few ulp of the sum of the terms' magnitudes.
  r.g_slack = 1e-5 * (sum_z + m * sum_w);
  r.h_slack = 1e-5 * (sum_z + sum_w);
  r.low_safe = r.g_min > r.g_slack;
  r.high_safe = r.h_min > r.h_slack;
  r.ok = true;
  return r;
}

// ---- the point path's fp32 model -----------------------------------------------------------------------------
// The vertex domain of the bound (see the head): all components finite, and all +-0 or kNdLaDomainMin <= max|c| <=
// kNdLaDomainMax.
inline bool NdLaPointInDomain(float x, float y, float z) {
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
  const float m = std::max(std::fabs(x), std::max(std::fabs(y), std::fabs(z)));
  return m == 0.0f || (m >= kNdLaDomainMin && m <= kNdLaDomainMax);
}
// The largest |u| the GPU can produce for the vertex (x, y, z) under the model: every evaluation order of d (the
// shader's ((x x + y y) + z z) and the other orders, each product rounded or fused into the next add), squares under
// 2^-126 kept or flushed, inversesqrt correctly rounded and -2..+2 ULP, u_i = fl(r v_i), |u| in double. A zero vector
// gives 0. ulps: the inversesqrt error the model allows (2 = Vulkan's; the host test also runs 0 and larger).
inline double NdLaPointUWorst(float x, float y, float z, int ulps = 2) {
  if (x == 0.0f && y == 0.0f && z == 0.0f) return 0.0;
  const float v[3] = {x, y, z};
  double worst = 0.0;
  // (the same set of evaluations as before, without the repeats - the flushed pass only where a square underflows (else
  // it is the kept pass again), each distinct d once - so the mesh check runs ~8x faster on the device)
  bool tiny = false;
  for (int i = 0; i < 3; ++i) tiny |= v[i] != 0.0f && std::fabs(v[i] * v[i]) < std::numeric_limits<float>::min();
  float seen[24];
  int ns = 0;
  for (int flush = 0; flush < (tiny ? 2 : 1); ++flush) {
    float sq[3];
    for (int i = 0; i < 3; ++i) {
      sq[i] = v[i] * v[i];
      if (flush && std::fabs(sq[i]) < std::numeric_limits<float>::min()) sq[i] = 0.0f;
    }
    // the sums: (a + b) + c over the 3 orders, each with plain or fused products
    float ds[12];
    int nd = 0;
    static constexpr int kOrder[3][3] = {{0, 1, 2}, {1, 2, 0}, {0, 2, 1}};
    for (const auto& o : kOrder) {
      const float ab = sq[o[0]] + sq[o[1]];
      ds[nd++] = ab + sq[o[2]];
      ds[nd++] = std::fma(v[o[2]], v[o[2]], ab);
      const float abf = std::fma(v[o[1]], v[o[1]], sq[o[0]]);
      ds[nd++] = abf + sq[o[2]];
      ds[nd++] = std::fma(v[o[2]], v[o[2]], abf);
    }
    for (int k = 0; k < nd; ++k) {
      const float d = std::fabs(ds[k]);
      bool dup = false;
      for (int j = 0; j < ns && !dup; ++j) dup = std::memcmp(&seen[j], &d, sizeof(d)) == 0;
      if (dup) continue;
      seen[ns++] = d;
      // inversesqrt(0) = inf -> FLT_MAX (the clamp); a non-finite d cannot occur in the domain
      float r0 = d > 0.0f ? float(1.0 / std::sqrt(double(d))) : std::numeric_limits<float>::max();
      if (!std::isfinite(r0)) r0 = std::numeric_limits<float>::max();
      float rs[9];
      int nr = 0;
      rs[nr++] = r0;
      float up = r0, dn = r0;
      for (int u = 0; u < ulps && nr + 2 <= 9; ++u) {
        up = std::nextafter(up, std::numeric_limits<float>::infinity());
        dn = std::nextafter(dn, 0.0f);
        rs[nr++] = std::min(up, std::numeric_limits<float>::max());
        rs[nr++] = dn;
      }
      for (int j = 0; j < nr; ++j) {
        double n2 = 0.0;
        for (int i = 0; i < 3; ++i) {
          const double ui = double(rs[j] * v[i]);
          n2 += ui * ui;
        }
        worst = std::max(worst, std::sqrt(n2));
      }
    }
  }
  return worst;
}

// ---- the vertex-buffer check ---------------------------------------------------------------------------------
// One position stream as the GPU reads it: the guest payload (big-endian words; the renderer byte-swaps every 4-byte
// word from the payload's start, CopyGuestWordsToHost), records at first + i * stride for every i whose `comps` floats
// lie inside the payload (first = the stream offset + the element offset). verdict: kMeshOk = every record in the domain
// and its model worst |u| <= kNdLaPointUBound; kMeshBad = a record that is not (no bound holds there); kMeshUnverified =
// the layout cannot be checked (misaligned, no record, too large: the caller keeps the old k).
enum NdLaMeshVerdict : uint8_t { kMeshUnverified = 0, kMeshOk, kMeshBad };
struct NdLaMeshStats {
  uint8_t verdict = kMeshUnverified;
  uint8_t why = 0;  // kMeshUnverified: 1 misaligned, 2 no record, 3 too large, 4 comps; kMeshBad: 5 domain, 6 bound
  uint32_t verts = 0, zero = 0, bad_index = UINT32_MAX;
  float bad[3] = {0.0f, 0.0f, 0.0f};
  double vmin = 0.0, vmax = 0.0;  // the smallest / largest |v| of the non-zero records
  double umax = 0.0;              // the model's worst |u| over the records
};
// (128 KB, ~11k FLOAT3 records - a lamp unit mesh is a few hundred; the check runs once per buffer and thread, a
// larger buffer stays unverified = k 2 rather than stall the worker / recorder for tens of ms)
inline constexpr size_t kNdLaMeshMaxBytes = size_t(1) << 17;
inline constexpr const char* kNdLaMeshWhy[] = {"-", "misaligned", "norecord", "large", "comps", "domain", "bound"};
inline float NdLaBeFloat(const uint8_t* p) {
  const uint32_t w = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
  float f;
  std::memcpy(&f, &w, sizeof(f));
  return f;
}
inline NdLaMeshStats NdLaMeshCheckBE(const uint8_t* payload, size_t size, size_t first, size_t stride,
                                     uint32_t comps) {
  NdLaMeshStats s;
  if (comps < 3 || comps > 4) {
    s.why = 4;
    return s;
  }
  if (!payload || !stride || (first & 3u) || (stride & 3u)) {
    s.why = 1;
    return s;
  }
  if (size > kNdLaMeshMaxBytes) {
    s.why = 3;
    return s;
  }
  const size_t rec = size_t(comps) * 4;
  if (first >= size || size - first < rec) {
    s.why = 2;
    return s;
  }
  s.vmin = std::numeric_limits<double>::infinity();
  for (size_t off = first; off <= size - rec; off += stride) {
    const float x = NdLaBeFloat(payload + off), y = NdLaBeFloat(payload + off + 4), z = NdLaBeFloat(payload + off + 8);
    const uint32_t i = s.verts++;
    if (!NdLaPointInDomain(x, y, z)) {
      if (s.verdict != kMeshBad) {
        s.verdict = kMeshBad;
        s.why = 5;
        s.bad_index = i;
        s.bad[0] = x;
        s.bad[1] = y;
        s.bad[2] = z;
      }
      continue;
    }
    const double n = std::sqrt(double(x) * x + double(y) * y + double(z) * z);
    if (n == 0.0) {
      ++s.zero;
    } else {
      s.vmin = std::min(s.vmin, n);
      s.vmax = std::max(s.vmax, n);
    }
    const double u = NdLaPointUWorst(x, y, z);
    s.umax = std::max(s.umax, u);
    if (!(u <= kNdLaPointUBound) && s.verdict != kMeshBad) {
      s.verdict = kMeshBad;
      s.why = 6;
      s.bad_index = i;
      s.bad[0] = x;
      s.bad[1] = y;
      s.bad[2] = z;
    }
    if (size - off < stride) break;
  }
  if (s.vmin == std::numeric_limits<double>::infinity()) s.vmin = 0.0;
  if (s.verdict != kMeshBad) s.verdict = kMeshOk;
  return s;
}

// ---- what the draw fetches -------------------------------------------------------------------------
// NdLaMeshCheckBE proves the records of the payload; the tight k also needs the draw to fetch ONLY those records (the
// recorder does not refuse an indexed draw whose indices leave the buffer - it only logs it - and the GPU then reads
// whatever follows the payload in its allocation), and the GPU's bytes at location 0 to be the word-swapped payload
// (ConvertGuestVertexPayload rewrites the bytes of non-FLOAT32 elements of the same stream after the word swap).
//
// The smallest and largest index of a whole guest index buffer as the GPU sees it (big-endian 16-bit, or 32-bit masked
// with `mask` = xenos::kVertexIndexMask, as CopyGuestIndicesToHost): every index any draw over this buffer can use (any
// start / count, a merged count, a fan or quad-list expansion, the vertex-cache order - all take entries of it; a
// restart entry is counted as an index: conservative). false: no whole entry.
inline bool NdLaIndexRangeBE(const uint8_t* p, size_t size, bool index32, uint32_t mask, uint32_t& lo, uint32_t& hi) {
  const size_t es = index32 ? 4 : 2;
  if (!p || size < es) return false;
  lo = UINT32_MAX;
  hi = 0;
  for (size_t off = 0; size - off >= es; off += es) {
    const uint32_t v = index32 ? ((uint32_t(p[off]) << 24) | (uint32_t(p[off + 1]) << 16) |
                                  (uint32_t(p[off + 2]) << 8) | uint32_t(p[off + 3])) & mask
                               : (uint32_t(p[off]) << 8) | uint32_t(p[off + 1]);
    lo = std::min(lo, v);
    hi = std::max(hi, v);
  }
  return true;
}
// An indexed draw (vertex = index + base, Vulkan's vertexOffset) or a sequential one ([first, first + count)) fetches
// only records 0 .. records - 1.
inline bool NdLaIndexedInRecords(int32_t base, uint32_t lo, uint32_t hi, uint32_t records) {
  return lo <= hi && int64_t(base) + int64_t(lo) >= 0 && int64_t(base) + int64_t(hi) < int64_t(records);
}
inline bool NdLaSequentialInRecords(uint32_t first, uint32_t count, uint32_t records) {
  return uint64_t(first) + uint64_t(count) <= uint64_t(records);
}
// Another element of the position's stream whose bytes the payload conversion rewrites (other_size bytes at
// other_offset in every record) can touch the position's bytes (pos_size at pos_offset): the records repeat every
// stride. true also for a layout the test cannot reason about (a record longer than the stride, a zero stride).
inline bool NdLaElementOverlaps(uint32_t pos_offset, uint32_t pos_size, uint32_t other_offset, uint32_t other_size,
                                uint32_t stride) {
  if (!stride || pos_size > stride || other_size > stride) return true;
  const int64_t d = (int64_t(other_offset) - int64_t(pos_offset)) % int64_t(stride);
  const int64_t dm = d < 0 ? d + stride : d;  // the other element's start in [0, stride) from the position's start
  return dm < int64_t(pos_size) || dm + int64_t(other_size) > int64_t(stride);
}

// ---- the mark hull ------------------------------------------
// G7: the title lights a lamp's px only where its MARK counted the stencil, i.e. inside the hull the vs1 mesh draws:
// P = c209 + s u, u = normalize(v) per vertex (the point path above; a zero vertex has no direction). N5 lights the
// analytic support sphere |P - c209| < r_eff. The sphere lies inside the hull when s * insphere >= r_eff, insphere =
// the largest radius of a ball about the origin that no triangle of the UNIT mesh (the normalised vertices) touches -
// for a closed, consistently oriented mesh whose winding number about the origin is +-1 that ball is inside the hull
// (the winding number is constant on it, = the origin's), convex or not.
// NdLaHullBE builds the unit mesh exactly as the draw assembles it: the stream's records (as NdLaMeshCheckBE), the
// guest index buffer (big-endian; 32-bit masked with index_mask, xenos::kVertexIndexMask, as CopyGuestIndicesToHost),
// [start, start + count) of it (indexed) or of the records (sequential), vertex = index + base, primitive restart on
// strips / fans as the recorder enables it (16-bit: the raw index, 32-bit: the masked one == restart_index), Xenos
// primitive types 4 (triangle list), 5 (fan: (0, i+1, i+2)), 6 (strip, alternate winding: Vulkan's (i, i+1+i%2,
// i+2-i%2)); any other type (quad / rect lists, ...) is unverified. Vertices are welded by their fp32 bits (+-0 as +0)
// and normalised in fp64. Degenerate triangles (a welded vertex twice) are skipped (no area; strips stitch with them).
// ok = every directed edge of the non-degenerate triangles exactly once and its reverse exactly once (closed,
// consistently oriented), the solid-angle winding about the origin +-1 (within 1e-6), the origin strictly inside:
// insphere = min over triangles of the origin-to-triangle distance x (1 - kNdLaHullShrink). Anything else:
// unverified with a why, insphere 0 (G7 refuses).
enum NdLaHullWhy : uint8_t {
  kHullWhyNone = 0, kHullWhyPrim, kHullWhyComps, kHullWhyMisaligned, kHullWhyLarge, kHullWhyNoRecord, kHullWhyIndex,
  kHullWhyRange, kHullWhyDomain, kHullWhyZero, kHullWhyEmpty, kHullWhyOpen, kHullWhyWinding, kHullWhyOrigin,
  kHullWhyCount
};
inline constexpr const char* kNdLaHullWhy[kHullWhyCount] = {"-",        "prim",  "comps", "misaligned", "large",
                                                            "norecord", "index", "range", "domain",     "zero",
                                                            "empty",    "open",  "winding", "origin"};
inline constexpr uint32_t kNdLaHullMaxIndices = 1u << 16;  // (a lamp mesh draws a few hundred indices)
inline constexpr double kNdLaHullShrink = 1e-5;  // insphere margin (fp32 u, P = c209 + s u in fp32: ~1e-6 relative)
inline constexpr double kNdLaHullWindingTol = 1e-6;
struct NdLaHull {
  uint8_t verdict = kMeshUnverified;  // kMeshOk (sourced) or kMeshUnverified (why)
  uint8_t why = kHullWhyNone;
  uint32_t prims = 0;     // triangles the draw assembles (degenerate ones included)
  uint32_t faces = 0;     // non-degenerate triangles
  uint32_t uniq = 0;      // welded vertices the draw uses
  uint32_t fetched = 0;   // vertices fetched (restart entries excluded)
  uint32_t rec_lo = 0, rec_hi = 0;  // the lowest / highest record fetched (fetched > 0; the device dump)
  bool closed = false;    // every directed edge once, its reverse once
  double winding = 0.0;   // solid-angle sum / 4 pi about the origin
  double insphere = 0.0;  // kMeshOk: min origin-to-triangle distance x (1 - kNdLaHullShrink); else 0
  double tri_min = 0.0;   // the min distance itself (diagnostics)
  double vmin = 0.0, vmax = 0.0;  // raw |v| of the fetched vertices
  std::vector<double> tri;        // kMeshOk: 9 doubles per face (the unit vertices a, b, c; NdLaHullRadiusAlong)
};
// The distance from the origin to triangle (a, b, c) (fp64; Ericson's closest point on a triangle).
inline double NdLaOriginTriDist(const double a[3], const double b[3], const double c[3]) {
  const auto dot = [](const double* x, const double* y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
  double ab[3], ac[3], ap[3], bp[3], cp[3], q[3];
  for (int i = 0; i < 3; ++i) {
    ab[i] = b[i] - a[i];
    ac[i] = c[i] - a[i];
    ap[i] = -a[i];
    bp[i] = -b[i];
    cp[i] = -c[i];
  }
  const auto at = [&](double s, double t) {  // |a + s ab + t ac|
    for (int i = 0; i < 3; ++i) q[i] = a[i] + s * ab[i] + t * ac[i];
    return std::sqrt(dot(q, q));
  };
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0.0 && d2 <= 0.0) return at(0.0, 0.0);
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0.0 && d4 <= d3) return at(1.0, 0.0);
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return at(d1 / (d1 - d3), 0.0);
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0.0 && d5 <= d6) return at(0.0, 1.0);
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return at(0.0, d2 / (d2 - d6));
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
    const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return at(1.0 - w, w);
  }
  const double den = 1.0 / (va + vb + vc);
  return at(vb * den, vc * den);
}
// The signed solid angle of triangle (a, b, c) seen from the origin (Van Oosterom - Strackee).
inline double NdLaSolidAngle(const double a[3], const double b[3], const double c[3]) {
  const auto dot = [](const double* x, const double* y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
  const double bc[3] = {b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2], b[0] * c[1] - b[1] * c[0]};
  const double la = std::sqrt(dot(a, a)), lb = std::sqrt(dot(b, b)), lc = std::sqrt(dot(c, c));
  const double num = dot(a, bc);
  const double den = la * lb * lc + dot(a, b) * lc + dot(a, c) * lb + dot(b, c) * la;
  return 2.0 * std::atan2(num, den);
}
inline NdLaHull NdLaHullBE(const uint8_t* vb, size_t vb_size, size_t first, size_t stride, uint32_t comps,
                           const uint8_t* ib, size_t ib_size, bool index32, uint32_t index_mask, bool indexed,
                           int32_t base_vertex, uint32_t start, uint32_t count, uint32_t prim, bool restart,
                           uint32_t restart_index) {
  NdLaHull h;
  const auto fail = [&h](uint8_t why) {
    h.verdict = kMeshUnverified;
    h.why = why;
    h.closed = false;
    h.insphere = 0.0;
    h.tri.clear();
    return h;
  };
  if (prim != 4u && prim != 5u && prim != 6u) return fail(kHullWhyPrim);
  if (comps < 3 || comps > 4) return fail(kHullWhyComps);
  if (!vb || !stride || (first & 3u) || (stride & 3u)) return fail(kHullWhyMisaligned);
  if (vb_size > kNdLaMeshMaxBytes || count > kNdLaHullMaxIndices) return fail(kHullWhyLarge);
  const size_t rec = size_t(comps) * 4;
  if (first >= vb_size || vb_size - first < rec) return fail(kHullWhyNoRecord);
  const uint64_t records = uint64_t((vb_size - first - rec) / stride) + 1;
  // the vertex (record) sequence the draw fetches; kRestart: a primitive restart
  constexpr uint32_t kRestart = UINT32_MAX;
  std::vector<uint32_t> seq;
  seq.reserve(count);
  const bool strip_like = prim == 5u || prim == 6u;
  if (indexed) {
    const size_t es = index32 ? 4 : 2;
    if (!ib || uint64_t(start) + uint64_t(count) > uint64_t(ib_size / es)) return fail(kHullWhyIndex);
    const bool use_restart = restart && strip_like && (index32 || restart_index <= 0xFFFFu);
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* p = ib + (size_t(start) + i) * es;
      const uint32_t v = index32 ? ((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) |
                                    uint32_t(p[3])) &
                                       index_mask
                                 : (uint32_t(p[0]) << 8) | uint32_t(p[1]);
      if (use_restart && v == restart_index) {
        seq.push_back(kRestart);
        continue;
      }
      const int64_t vert = int64_t(base_vertex) + int64_t(v);
      if (vert < 0 || uint64_t(vert) >= records) return fail(kHullWhyRange);
      seq.push_back(uint32_t(vert));
    }
  } else {
    if (uint64_t(start) + uint64_t(count) > records) return fail(kHullWhyRange);
    for (uint32_t i = 0; i < count; ++i) seq.push_back(start + i);
  }
  // weld (fp32 bits, +-0 as +0) and normalise in fp64: rec_id = (record, weld id) sorted by record
  struct Key {
    uint32_t b[3];
    bool operator<(const Key& o) const {
      for (int i = 0; i < 3; ++i)
        if (b[i] != o.b[i]) return b[i] < o.b[i];
      return false;
    }
  };
  std::vector<double> unit;  // per weld id: the unit vector
  std::vector<std::pair<uint32_t, uint32_t>> rec_id;
  {
    std::vector<uint32_t> recs;
    recs.reserve(seq.size());
    for (uint32_t r : seq)
      if (r != kRestart) recs.push_back(r);
    h.fetched = uint32_t(recs.size());
    std::sort(recs.begin(), recs.end());
    recs.erase(std::unique(recs.begin(), recs.end()), recs.end());
    if (!recs.empty()) {
      h.rec_lo = recs.front();
      h.rec_hi = recs.back();
    }
    std::vector<std::pair<Key, uint32_t>> by_key;  // (key, record)
    by_key.reserve(recs.size());
    h.vmin = std::numeric_limits<double>::infinity();
    for (uint32_t r : recs) {
      const uint8_t* p = vb + first + size_t(r) * stride;
      const float x = NdLaBeFloat(p), y = NdLaBeFloat(p + 4), z = NdLaBeFloat(p + 8);
      if (!NdLaPointInDomain(x, y, z)) return fail(kHullWhyDomain);
      if (x == 0.0f && y == 0.0f && z == 0.0f) return fail(kHullWhyZero);
      const double n = std::sqrt(double(x) * x + double(y) * y + double(z) * z);
      h.vmin = std::min(h.vmin, n);
      h.vmax = std::max(h.vmax, n);
      Key k;
      const float c[3] = {x == 0.0f ? 0.0f : x, y == 0.0f ? 0.0f : y, z == 0.0f ? 0.0f : z};
      std::memcpy(k.b, c, sizeof(k.b));
      by_key.push_back({k, r});
    }
    if (h.vmin == std::numeric_limits<double>::infinity()) h.vmin = 0.0;
    std::sort(by_key.begin(), by_key.end(), [](const std::pair<Key, uint32_t>& a, const std::pair<Key, uint32_t>& b) {
      return a.first < b.first || (!(b.first < a.first) && a.second < b.second);
    });
    rec_id.reserve(by_key.size());
    for (size_t i = 0; i < by_key.size(); ++i) {
      if (i == 0 || by_key[i - 1].first < by_key[i].first) {
        float c[3];
        std::memcpy(c, by_key[i].first.b, sizeof(c));
        const double n = std::sqrt(double(c[0]) * c[0] + double(c[1]) * c[1] + double(c[2]) * c[2]);
        for (int j = 0; j < 3; ++j) unit.push_back(double(c[j]) / n);
      }
      rec_id.push_back({by_key[i].second, uint32_t(unit.size() / 3 - 1)});
    }
    std::sort(rec_id.begin(), rec_id.end());
    h.uniq = uint32_t(unit.size() / 3);
  }
  const auto id_of = [&rec_id](uint32_t r) {
    return std::lower_bound(rec_id.begin(), rec_id.end(), std::make_pair(r, uint32_t(0)))->second;
  };
  // assemble the triangles: 3 weld ids per non-degenerate one
  std::vector<uint32_t> faces;
  const auto emit = [&](uint32_t ra, uint32_t rb, uint32_t rc) {
    ++h.prims;
    const uint32_t a = id_of(ra), b = id_of(rb), c = id_of(rc);
    if (a == b || b == c || a == c) return;
    faces.push_back(a);
    faces.push_back(b);
    faces.push_back(c);
  };
  if (prim == 4u) {
    for (size_t i = 0; i + 3 <= seq.size(); i += 3) emit(seq[i], seq[i + 1], seq[i + 2]);
  } else {
    size_t s0 = 0;
    for (size_t e = 0; e <= seq.size(); ++e) {
      if (e < seq.size() && seq[e] != kRestart) continue;
      const size_t m = e - s0;  // the segment [s0, e)
      for (size_t j = 0; j + 3 <= m; ++j) {
        if (prim == 6u) {
          if (j & 1u) emit(seq[s0 + j], seq[s0 + j + 2], seq[s0 + j + 1]);
          else emit(seq[s0 + j], seq[s0 + j + 1], seq[s0 + j + 2]);
        } else {
          emit(seq[s0], seq[s0 + j + 1], seq[s0 + j + 2]);
        }
      }
      s0 = e + 1;
    }
  }
  h.faces = uint32_t(faces.size() / 3);
  if (!h.faces) return fail(kHullWhyEmpty);
  // closed and consistently oriented: every directed edge once, its reverse once
  std::vector<uint64_t> edges;
  edges.reserve(faces.size());
  for (size_t f = 0; f < faces.size(); f += 3)
    for (int k = 0; k < 3; ++k) edges.push_back(uint64_t(faces[f + k]) << 32 | faces[f + (k + 1) % 3]);
  std::sort(edges.begin(), edges.end());
  for (size_t i = 0; i < edges.size(); ++i) {
    if (i + 1 < edges.size() && edges[i + 1] == edges[i]) return fail(kHullWhyOpen);
    const uint64_t rev = (edges[i] << 32) | (edges[i] >> 32);
    if (!std::binary_search(edges.begin(), edges.end(), rev)) return fail(kHullWhyOpen);
  }
  h.closed = true;
  // the winding about the origin and the insphere
  double omega = 0.0, dmin = std::numeric_limits<double>::infinity();
  for (size_t f = 0; f < faces.size(); f += 3) {
    const double* a = &unit[size_t(faces[f]) * 3];
    const double* b = &unit[size_t(faces[f + 1]) * 3];
    const double* c = &unit[size_t(faces[f + 2]) * 3];
    omega += NdLaSolidAngle(a, b, c);
    dmin = std::min(dmin, NdLaOriginTriDist(a, b, c));
  }
  h.winding = omega / (4.0 * 3.14159265358979323846);
  h.tri_min = dmin;
  if (!(std::fabs(std::fabs(h.winding) - 1.0) <= kNdLaHullWindingTol)) return fail(kHullWhyWinding);
  if (!(dmin > 0.0)) return fail(kHullWhyOrigin);
  h.insphere = dmin * (1.0 - kNdLaHullShrink);
  h.tri.reserve(faces.size() * 3);
  for (uint32_t id : faces)
    for (int j = 0; j < 3; ++j) h.tri.push_back(unit[size_t(id) * 3 + j]);
  h.verdict = kMeshOk;
  return h;
}
// The hull's radius along `dir` from the origin: the nearest triangle the ray hits (fp64 Moller - Trumbore), in
// unit-mesh units; -1: no sourced hull, a zero direction or no hit. Diagnostics only (the n5 l-cover lamp line's hr=).
inline double NdLaHullRadiusAlong(const NdLaHull& h, const double dir[3]) {
  const double n = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
  if (h.verdict != kMeshOk || !(n > 0.0) || !std::isfinite(n)) return -1.0;
  const double d[3] = {dir[0] / n, dir[1] / n, dir[2] / n};
  double best = std::numeric_limits<double>::infinity();
  for (size_t f = 0; f + 9 <= h.tri.size(); f += 9) {
    const double* a = &h.tri[f];
    const double e1[3] = {h.tri[f + 3] - a[0], h.tri[f + 4] - a[1], h.tri[f + 5] - a[2]};
    const double e2[3] = {h.tri[f + 6] - a[0], h.tri[f + 7] - a[1], h.tri[f + 8] - a[2]};
    const double p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
    const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (!(std::fabs(det) > 1e-300)) continue;
    const double inv = 1.0 / det;
    const double t0[3] = {-a[0], -a[1], -a[2]};
    const double u = (t0[0] * p[0] + t0[1] * p[1] + t0[2] * p[2]) * inv;
    if (u < -1e-12 || u > 1.0 + 1e-12) continue;
    const double q[3] = {t0[1] * e1[2] - t0[2] * e1[1], t0[2] * e1[0] - t0[0] * e1[2], t0[0] * e1[1] - t0[1] * e1[0]};
    const double v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (v < -1e-12 || u + v > 1.0 + 1e-12) continue;
    const double t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    if (t > 0.0) best = std::min(best, t);
  }
  return best == std::numeric_limits<double>::infinity() ? -1.0 : best;
}

}  // namespace quest_ndla
