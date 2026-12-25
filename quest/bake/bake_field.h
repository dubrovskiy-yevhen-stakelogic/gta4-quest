// BAKE pilot step 3/4 (static lamps baked, their dynamics lost, the overall look kept; default OFF): the runtime's side
// of the host-built light field (quest/tools/bake/bk_field.py, file format BKF3) - pure C++, no Vulkan, host-tested
// (quest/bake/tests/bake_field_test.cpp).
//
// The field replaces a BOUNDED set of static world lamps (ps6 family; quest/tools/bake/bk_manifest.py) inside one zone:
// per node two direction lobes + ambient, E(n) = C1 sat(n. d1) + C2 sat(n. d2) + Camb (the lamps' colF summed: the ps6
// attenuation, spot and colour; bk_field.py lamp_colf; every lamp belongs to one global lobe slot, so the blend across
// nodes keeps a lamp's light in its own lobe - BKF2's single lobe lost 40-65 % on faces lit from two opposite lamps),
// sparse 4^3-cell bricks only where a lamp's support reaches. At run time
// (quest/n5/n5.inc + n5_l.inc, gta4_quest_bake != 0, FAR LAMPS live): a pair whose contribution constants hash to a
// field lamp (LampKey, quest/bake/bake_manifest.h) is classified FAR off the list (pos -1: skipped by live B's role skip,
// drawn by nobody), and ONE extra full-screen draw after the B draw adds the field (quest/bake/shaders/bake_field.frag).
// A frame where any field lamp is LEFT (title in place) bakes nothing (the frame classified again without the field).
//
// File (little-endian, bk_field.py write()):
//   0   'BKF3'                 4   u32 version 3        8   u32 brick grid bx, by, bz   20  f32 origin x, y, z
//   32  f32 spacing h (m)      36  u32 lamp count       40  u64 manifest hash
//   48  f32 zone min xyz, max xyz                        72  u32 brick count, u32 brick edge (4)
//   80  lamps: u64 key, f32 x, y, z, radius  (24 B each)
//       ('BKF4' / version 4, BAKE city: + f32 w = the baked c219.w, 28 B each - the runtime's frame gain compares the
//       emitted intensity of the matched pairs with it; quest/bake/bake_city.h)..
//   brick map: bx*by*bz u32 (x fastest; 0xFFFFFFFF empty)..
//   bricks: 125 nodes x 4 u32 (C1, C2, Camb RGB9E5; d1 | d2 << 16, each octahedral snorm8 x | y << 8), x fastest
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace quest_bake {

inline constexpr uint32_t kBkfVersion = 3;
inline constexpr uint32_t kBkfEdge = 4;                       // cells per brick edge
inline constexpr uint32_t kBkfNodes = (kBkfEdge + 1) * (kBkfEdge + 1) * (kBkfEdge + 1);  // 125
inline constexpr size_t kBkfHeader = 80;
inline constexpr size_t kBkfLampBytes = 24;   // BKF3
inline constexpr size_t kBkfLampBytes4 = 28;  // BKF4 (+ w)
inline constexpr uint64_t kBkfMaxCells = 1ull << 24;          // brick grid cells (a 64 MiB map at most)
inline constexpr uint64_t kBkfMaxGpuBytes = 96ull << 20;      // map + bricks (the SSBO; also checked vs the device)
inline constexpr uint32_t kBkfEmpty = 0xFFFFFFFFu;
inline constexpr uint32_t kBkfMaxLamps = 4096;

// The parsed field. gpu: the SSBO words - the brick map (u32, padded to a multiple of 4) then the bricks (4 u32 per
// node); node_base: the first brick's uvec4 index.
struct BakeField {
  bool ok = false;
  std::string why;  // the refusal ("" when ok)
  uint32_t bdim[3] = {0, 0, 0};
  uint32_t bricks = 0;
  float origin[3] = {0, 0, 0};
  float spacing = 0.0f;
  float zone[6] = {0, 0, 0, 0, 0, 0};
  uint64_t hash = 0;
  std::vector<uint64_t> keys;   // per lamp (file order)
  std::vector<float> lamps;     // per lamp x, y, z, radius
  std::vector<float> lamp_w;    // per lamp the baked c219.w (BKF4; -1 = unknown, BKF3)
  uint32_t version = 0;
  std::unordered_set<uint64_t> key_set;
  std::vector<uint32_t> gpu;
  uint32_t node_base = 0;       // uvec4 index of brick 0 in gpu
  uint64_t GpuBytes() const { return uint64_t(gpu.size()) * 4u; }
  bool Has(uint64_t key) const { return key_set.count(key) != 0; }
};

namespace detail {
inline uint32_t U32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}
inline float F32(const uint8_t* p) {
  float v;
  std::memcpy(&v, p, 4);
  return v;
}
inline uint64_t U64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}
}  // namespace detail

// Parses and validates a BKF3 image. Every size / index / bound is checked before it is used: a malformed file is
// refused (f.ok false, f.why the first failed rule), never read out of range.
inline bool ParseBakeField(const uint8_t* b, size_t n, BakeField& f) {
  using namespace detail;
  f = BakeField{};
  const auto refuse = [&](const char* why) {
    f.ok = false;
    f.why = why;
    return false;
  };
  if (!b || n < kBkfHeader) return refuse("short");
  if (std::memcmp(b, "BKF3", 4) == 0) {
    if (U32(b + 4) != kBkfVersion) return refuse("version");
    f.version = 3;
  } else if (std::memcmp(b, "BKF4", 4) == 0) {
    if (U32(b + 4) != 4u) return refuse("version");
    f.version = 4;
  } else {
    return refuse("magic");
  }
  const size_t lamp_bytes = f.version == 4 ? kBkfLampBytes4 : kBkfLampBytes;
  for (int i = 0; i < 3; ++i) f.bdim[i] = U32(b + 8 + 4 * i);
  for (int i = 0; i < 3; ++i) f.origin[i] = F32(b + 20 + 4 * i);
  f.spacing = F32(b + 32);
  const uint32_t nl = U32(b + 36);
  f.hash = U64(b + 40);
  for (int i = 0; i < 6; ++i) f.zone[i] = F32(b + 48 + 4 * i);
  f.bricks = U32(b + 72);
  if (U32(b + 76) != kBkfEdge) return refuse("edge");
  if (!(f.spacing > 0.0f) || !std::isfinite(f.spacing)) return refuse("spacing");
  for (float v : f.origin)
    if (!std::isfinite(v)) return refuse("origin");
  for (int i = 0; i < 3; ++i)
    if (!std::isfinite(f.zone[i]) || !std::isfinite(f.zone[i + 3]) || !(f.zone[i] < f.zone[i + 3]))
      return refuse("zone");
  uint64_t cells = 1;
  for (uint32_t d : f.bdim) {
    if (d == 0 || d > kBkfMaxCells) return refuse("dims");
    cells *= d;
    if (cells > kBkfMaxCells) return refuse("dims");
  }
  if (nl == 0 || nl > kBkfMaxLamps) return refuse("lamps");
  if (f.bricks == 0 || f.bricks > cells) return refuse("bricks");
  const uint64_t want = kBkfHeader + uint64_t(nl) * lamp_bytes + cells * 4u + uint64_t(f.bricks) * kBkfNodes * 16u;
  if (uint64_t(n) != want) return refuse("size");
  const uint64_t map_words = (cells + 3u) & ~uint64_t(3);
  const uint64_t gpu_words = map_words + uint64_t(f.bricks) * kBkfNodes * 4u;
  if (gpu_words * 4u > kBkfMaxGpuBytes) return refuse("gpu_bytes");
  // the zone holds the grid's origin; the grid covers the zone (bk_field.py: origin = zone min, ceil)
  const double bs = double(f.spacing) * kBkfEdge;
  for (int i = 0; i < 3; ++i) {
    if (std::fabs(double(f.origin[i]) - double(f.zone[i])) > 1e-3) return refuse("origin_zone");
    if (double(f.origin[i]) + bs * f.bdim[i] < double(f.zone[i + 3]) - 1e-3) return refuse("grid_cover");
  }
  // lamps: unique keys, finite, every support sphere inside the zone (removal needs full coverage)
  const uint8_t* lp = b + kBkfHeader;
  f.keys.resize(nl);
  f.lamps.resize(size_t(nl) * 4u);
  f.lamp_w.assign(nl, -1.0f);
  for (uint32_t i = 0; i < nl; ++i) {
    const uint8_t* q = lp + size_t(i) * lamp_bytes;
    f.keys[i] = U64(q);
    for (int k = 0; k < 4; ++k) f.lamps[size_t(i) * 4u + k] = F32(q + 8 + 4 * k);
    if (f.version == 4) {
      f.lamp_w[i] = F32(q + 24);
      if (!std::isfinite(f.lamp_w[i]) || f.lamp_w[i] < 0.0f) return refuse("lamp_w");
    }
    const float* L = &f.lamps[size_t(i) * 4u];
    for (int k = 0; k < 4; ++k)
      if (!std::isfinite(L[k])) return refuse("lamp_nonfinite");
    if (!(L[3] > 0.0f)) return refuse("lamp_radius");
    for (int k = 0; k < 3; ++k)
      if (L[k] - L[3] < f.zone[k] - 1e-3f || L[k] + L[3] > f.zone[k + 3] + 1e-3f) return refuse("lamp_zone");
    if (!f.key_set.insert(f.keys[i]).second) return refuse("lamp_dup");
  }
  // the map: every entry empty or a brick index; every brick referenced exactly once
  const uint8_t* mp = lp + size_t(nl) * lamp_bytes;
  f.gpu.assign(size_t(gpu_words), 0u);
  std::vector<uint8_t> seen(f.bricks, 0);
  for (uint64_t c = 0; c < cells; ++c) {
    const uint32_t v = U32(mp + c * 4u);
    if (v != kBkfEmpty) {
      if (v >= f.bricks) return refuse("map_index");
      if (seen[v]++) return refuse("map_dup");
    }
    f.gpu[size_t(c)] = v;
  }
  for (uint64_t c = cells; c < map_words; ++c) f.gpu[size_t(c)] = kBkfEmpty;
  for (uint8_t s : seen)
    if (!s) return refuse("brick_unused");
  std::memcpy(f.gpu.data() + map_words, mp + cells * 4u, size_t(f.bricks) * kBkfNodes * 16u);
  f.node_base = uint32_t(map_words / 4u);
  f.ok = true;
  return true;
}

// ---- the shader's evaluation, mirrored on the host (bake_field.frag bkSample): the test's oracle --------------------
inline void Un9e5(uint32_t u, float c[3]) {
  const float s = std::ldexp(1.0f, int(u >> 27) - 24);
  c[0] = float(u & 511u) * s;
  c[1] = float((u >> 9) & 511u) * s;
  c[2] = float((u >> 18) & 511u) * s;
}
// one octahedral direction in 16 bits: snorm8 x | y << 8
inline void Oct8Decode(uint32_t u, float d[3]) {
  const float qx = std::fmax(float(int8_t(uint8_t(u & 0xFFu))) / 127.0f, -1.0f);
  const float qy = std::fmax(float(int8_t(uint8_t((u >> 8) & 0xFFu))) / 127.0f, -1.0f);
  const float z = 1.0f - std::fabs(qx) - std::fabs(qy);
  const float t = std::fmax(-z, 0.0f);
  d[0] = qx - (qx >= 0.0f ? t : -t);
  d[1] = qy - (qy >= 0.0f ? t : -t);
  d[2] = z;
  const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  for (int i = 0; i < 3; ++i) d[i] /= l;
}
// The field at P: false outside the grid / in an empty brick (no light); else the trilinear lobes c1 / c2, ambient and
// each lobe's luminance-weighted direction d1 / d2 (normalized; (0, 0, 1) when the lobe is empty).
inline bool SampleField(const BakeField& f, const float P[3], float c1[3], float c2[3], float camb[3], float d1[3],
                        float d2[3]) {
  float fx[3], bf[3];
  for (int i = 0; i < 3; ++i) {
    fx[i] = (P[i] - f.origin[i]) / f.spacing;
    bf[i] = std::floor(fx[i] / float(kBkfEdge));
    if (bf[i] < 0.0f || bf[i] >= float(f.bdim[i])) return false;
  }
  const uint32_t bx = uint32_t(bf[0]), by = uint32_t(bf[1]), bz = uint32_t(bf[2]);
  const uint64_t mi = (uint64_t(bz) * f.bdim[1] + by) * f.bdim[0] + bx;
  const uint32_t br = f.gpu[size_t(mi)];
  if (br == kBkfEmpty || br >= f.bricks) return false;
  uint32_t i0[3];
  float t[3];
  for (int i = 0; i < 3; ++i) {
    const float lf = fx[i] - float(kBkfEdge) * bf[i];
    i0[i] = uint32_t(std::fmin(std::fmax(std::floor(lf), 0.0f), float(kBkfEdge - 1)));
    t[i] = std::fmin(std::fmax(lf - float(i0[i]), 0.0f), 1.0f);
  }
  const size_t nb = (size_t(f.node_base) + size_t(br) * kBkfNodes) * 4u;
  float v1[3] = {0, 0, 0}, v2[3] = {0, 0, 0};
  for (int i = 0; i < 3; ++i) c1[i] = c2[i] = camb[i] = 0.0f;
  for (uint32_t dz = 0; dz < 2; ++dz)
    for (uint32_t dy = 0; dy < 2; ++dy)
      for (uint32_t dx = 0; dx < 2; ++dx) {
        const float w = (dx ? t[0] : 1 - t[0]) * (dy ? t[1] : 1 - t[1]) * (dz ? t[2] : 1 - t[2]);
        const uint32_t nn = ((i0[2] + dz) * (kBkfEdge + 1) + (i0[1] + dy)) * (kBkfEdge + 1) + (i0[0] + dx);
        const uint32_t* q = &f.gpu[nb + size_t(nn) * 4u];
        float a[3], b[3], c[3], o1[3], o2[3];
        Un9e5(q[0], a);
        Un9e5(q[1], b);
        Un9e5(q[2], c);
        Oct8Decode(q[3] & 0xFFFFu, o1);
        Oct8Decode(q[3] >> 16, o2);
        const float la = 0.2126f * a[0] + 0.7152f * a[1] + 0.0722f * a[2];
        const float lb = 0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2];
        for (int i = 0; i < 3; ++i) {
          c1[i] += w * a[i];
          c2[i] += w * b[i];
          camb[i] += w * c[i];
          v1[i] += w * la * o1[i];
          v2[i] += w * lb * o2[i];
        }
      }
  const auto norm = [](const float v[3], float d[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0.0f) {
      for (int i = 0; i < 3; ++i) d[i] = v[i] / l;
    } else {
      d[0] = d[1] = 0.0f;
      d[2] = 1.0f;
    }
  };
  norm(v1, d1);
  norm(v2, d2);
  return true;
}
// E(P, n) of the field (bake_field.frag's diffuse before albedo / gates); false = no field there (E = 0)
inline bool EvalField(const BakeField& f, const float P[3], const float n[3], float E[3]) {
  float c1[3], c2[3], ca[3], d1[3], d2[3];
  for (int i = 0; i < 3; ++i) E[i] = 0.0f;
  if (!SampleField(f, P, c1, c2, ca, d1, d2)) return false;
  const float s1 = std::fmin(std::fmax(n[0] * d1[0] + n[1] * d1[1] + n[2] * d1[2], 0.0f), 1.0f);
  const float s2 = std::fmin(std::fmax(n[0] * d2[0] + n[1] * d2[1] + n[2] * d2[2], 0.0f), 1.0f);
  for (int i = 0; i < 3; ++i) E[i] = c1[i] * s1 + c2[i] * s2 + ca[i];
  return true;
}

// ---- the uniform block of the bake draw (set 2 binding 0, std140 uvec4 q[16]; bake_field.frag) ----------------------
//   q[0..3]  the analytic ray map (ray0, ray_x, ray_y, ndc_map: nd_raymap.h, as the tile quads' block)
//   q[4..7]  PS c12, c15, c208, c209 (the list header's first 4 vec4: the head's PS constants)
//   q[8]     origin xyz, 1 / spacing          q[9]  brick grid xyz, brick count
//   q[10]    zone min xyz, gain               q[11] zone max xyz, 0
//   q[12]    map base (uvec4 index, 0), node base (uvec4 index), flags, 0
inline constexpr uint32_t kBakeBlockWords = 64;  // 16 uvec4 = 256 B
inline constexpr uint32_t kBakeFlagSpec = 1u;    // the aggregated specular term (step 5)
inline void PackBakeBlock(const BakeField& f, const float ray[16], const uint32_t ps_words[16], float gain,
                          uint32_t flags, uint32_t out[kBakeBlockWords]) {
  std::memset(out, 0, kBakeBlockWords * 4u);
  std::memcpy(out, ray, 64);
  std::memcpy(out + 16, ps_words, 64);
  float h[4] = {f.origin[0], f.origin[1], f.origin[2], 1.0f / f.spacing};
  std::memcpy(out + 32, h, 16);
  out[36] = f.bdim[0];
  out[37] = f.bdim[1];
  out[38] = f.bdim[2];
  out[39] = f.bricks;
  float z0[4] = {f.zone[0], f.zone[1], f.zone[2], gain};
  float z1[4] = {f.zone[3], f.zone[4], f.zone[5], 0.0f};
  std::memcpy(out + 40, z0, 16);
  std::memcpy(out + 44, z1, 16);
  out[48] = 0u;
  out[49] = f.node_base;
  out[50] = flags;
}

}  // namespace quest_bake
