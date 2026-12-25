// The EXACT clip-volume rejection test of a shadowzdir_vs0 shadow occluder against the sun-shadow atlas, std only (host
// test quest/m28/tests/c1_tests.cpp; renderer glue: the P-C1b census in quest/deferred/nd_sh_probe.inc,
// gta4_quest_cull_sh 1).
//
// shadowzdir_vs0 (stock 606CAAE14A8D7016; the formula is checked against nd_vs_slice.h on the real module, never
// against a hand reading of its swizzles), c[n] = VS register n (host floats, 4 per register):
//   a0 = clamp(floor(trunc(c56.y) + 0.5), -256, 255);   s = (a0 < 48) ? c[208 + min(a0, 47)].xy: 0
//   W  = x c0.xyz + y c1.xyz + z c2.xyz + c3.xyz                       (world, RAGE rows; p.w is never read)
//   L  = W.x c60.xyz + W.y c61.xyz + W.z c62.xyz + c63.xyz            (light view)
//   X  = c57.z L.x   Y = c57.z L.y   A = (0.5 c57.w) L.z   Z = NMax(A, 0)   Wc = 2 + (c57.z s.x) L.x + (c57.z s.y) L.y
//   gl_Position = (X + o.x Wc, -(Y + o.y Wc), Z, Wc),  o = shared[34].zw (the host half pixel, |o| <= 1 / atlas side)
// X, Y, A, Wc are affine in the object position p: four linear forms l(p) = g. p + h (C1Vs0Forms, in double).
// A primitive's points are convex combinations of its vertices in clip space, and every vertex lies in the draw's
// object AABB, so a box whose minimum (l(c) - |g|. e over centre c / half extent e) of one plane form is above that
// plane's epsilon has no point in the clip volume -- the draw writes no pixel, whatever the stencil, depth, viewport or
// scissor (C1Test). Planes: +x, -x, +y, -y (with o in epsilon), far z (A - Wc: Z >= A; only when the draw's
// PA_CL_CLIP_CNTL clip_disable bit 16 is 0, i.e. no depth clamp, C1ZTest), and the exact w < 0 plane (the clip volume
// lies in w >= 0). No near plane (Z >= 0 always).
// Epsilon of a plane, each term at its maximum over the box:
//   * host offset o: o_max * max|Wc| (planes x / y only), o_max = 1 / min(atlas width, height);
//   * the SH5 margin: margin_rel (2^-10) * max|Wc|;
//   * fp32: fp_rel (2^-18) * (B_first + B_Wc) with B through the ABSOLUTE composed matrices,
//       v = |M_W| |p|max + |t_W|,  u = |M_L| v + |t_L|,  B_X = |c57.z| u.x,  B_Y = |c57.z| u.y,  B_A = |0.5 c57.w| u.z,
//       B_Wc = |c57.z s.x| u.x + |c57.z s.y| u.y + 2
//     (|p|max = the box corner of largest modulus per axis): any order, FMA or not, flushed denormals;
//   * plus 2^-100 absolute.
// An epsilon error can only KEEP a draw, never drop one that writes. Not culled (never "outside"): a0 < 0, a
// non-finite constant, a non-finite box (the scanner's nonfinite flag: the guest's 0 * inf = 0 rule can make such a
// vertex finite and inside), magnitudes near fp32 overflow (kC1Range).
//
// Also here: the decode of PA_CL_CLIP_CNTL (device + 10564: bit 16 clip_disable = depth clamp, bit 19 = depth range
// 0..1), the bounds key the C1 table will use (POSITION stream, its buffer, declaration epoch, IB, draw range;
// compared whole) and the bounds scanner (NdCensusBounds rules, but a non-finite position is a FLAG, not a skip,
// and primitive restart follows the host -- C1RestartEffective, the masked 32-bit compare -- not NdCensusBounds).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace quest_nd {

// ------------------------------------------------------------------------------------------- clip control --
inline constexpr uint32_t kC1ClipControlOffset = 10564;  // 0x2944, the packed PA_CL_CLIP_CNTL of the device
struct C1ClipControl {
  bool clip_disable = false;  // bit 16: no depth clip (Vulkan depth clamp)
  bool zero_to_one = false;   // bit 19: depth range 0..1 (else -1..1); the far plane z <= w is the same in both
};
inline C1ClipControl C1DecodeClipControl(uint32_t word) {
  C1ClipControl c;
  c.clip_disable = ((word >> 16) & 1u) != 0;
  c.zero_to_one = ((word >> 19) & 1u) != 0;
  return c;
}
// The far-z plane may be used: the cvar allows it and the draw does not clamp depth.
inline bool C1ZTest(uint32_t clip_control_word, bool z_cvar) {
  return z_cvar && !C1DecodeClipControl(clip_control_word).clip_disable;
}

// ---------------------------------------------------------------------------------------------- the key --
// Integers only (the title builds it from guest words, the worker / census from the command). Compared whole.
struct C1BoundsKey {
  uint32_t pos_stream = 0;      // the POSITION (usage 0, index 0) element's stream, NOT stream 0
  uint32_t vb_handle = 0, vb_address = 0, vb_size = 0, stream_offset = 0, stride = 0;
  uint32_t pos_offset = 0, pos_type = 0;  // within the vertex; FLOAT3 0x2A23B9 / FLOAT4 0x1A23A6
  uint64_t decl = 0, decl_epoch = 0;      // declaration identity and the epoch of its contents
  uint32_t ib_handle = 0, ib_address = 0, ib_size = 0, ib_32 = 0;
  uint32_t start = 0, count = 0;          // start index / index count (DrawPrimitive: start vertex / count)
  int32_t base_vertex = 0;
  uint32_t restart = 0, restart_index = 0, prim = 0, indexed = 0;
  bool operator==(const C1BoundsKey& o) const {
    return pos_stream == o.pos_stream && vb_handle == o.vb_handle && vb_address == o.vb_address &&
           vb_size == o.vb_size && stream_offset == o.stream_offset && stride == o.stride &&
           pos_offset == o.pos_offset && pos_type == o.pos_type && decl == o.decl && decl_epoch == o.decl_epoch &&
           ib_handle == o.ib_handle && ib_address == o.ib_address && ib_size == o.ib_size && ib_32 == o.ib_32 &&
           start == o.start && count == o.count && base_vertex == o.base_vertex && restart == o.restart &&
           restart_index == o.restart_index && prim == o.prim && indexed == o.indexed;
  }
};
inline uint64_t C1Mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  h ^= h >> 31;
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}
inline uint64_t C1KeyHash(const C1BoundsKey& k) {
  uint64_t h = C1Mix(0xC1C1, uint64_t(k.pos_stream) << 32 | k.vb_handle);
  h = C1Mix(h, uint64_t(k.vb_address) << 32 | k.vb_size);
  h = C1Mix(h, uint64_t(k.stream_offset) << 32 | k.stride);
  h = C1Mix(h, uint64_t(k.pos_offset) << 32 | k.pos_type);
  h = C1Mix(h, k.decl);
  h = C1Mix(h, k.decl_epoch);
  h = C1Mix(h, uint64_t(k.ib_handle) << 32 | k.ib_address);
  h = C1Mix(h, uint64_t(k.ib_size) << 32 | k.ib_32);
  h = C1Mix(h, uint64_t(k.start) << 32 | k.count);
  h = C1Mix(h, uint64_t(uint32_t(k.base_vertex)) << 32 | k.restart);
  h = C1Mix(h, uint64_t(k.restart_index) << 32 | (k.prim << 1 | k.indexed));
  return h;
}
struct C1BoundsKeyHasher {
  size_t operator()(const C1BoundsKey& k) const { return size_t(C1KeyHash(k)); }
};

// ------------------------------------------------------------------------------------------- the scanner --
enum C1ScanStatus : uint8_t { kC1ScanOk = 0, kC1ScanEmpty, kC1ScanPartial };
struct C1Bounds {
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};
  uint64_t vertices = 0;   // finite vertices taken into the box
  uint64_t nonfinite = 0;  // vertices with a non-finite x, y or z (the draw must not be culled)
  uint8_t status = kC1ScanEmpty;
  bool usable() const { return status == kC1ScanOk && nonfinite == 0; }
};
inline float C1LoadBeFloat(const uint8_t* p) {
  const uint32_t w = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
  float f;
  std::memcpy(&f, &w, 4);
  return f;
}
inline constexpr uint32_t kC1VertexIndexMask = (1u << 24) - 1;  // xenos::kVertexIndexMask
inline constexpr uint64_t kC1MaxScan = 1ull << 20;              // as NdCensusBounds

// Primitive restart as the host applies it (graphics_system.cpp RecordIndexedPrimitive: guest_restart_enabled =
// restart && the Vulkan topology is a strip or fan && (32-bit indices || restart_index <= 0xFFFF);
// native_pipeline_policy.h NativePrimitiveTopology: line strip 3, triangle fan 5, triangle strip 6, rect list 8 ->
// strip). A list with the guest restart flag draws the restart-valued index as an ordinary vertex.
inline bool C1RestartEffective(bool restart, uint32_t prim, bool index32, uint32_t restart_index) {
  const bool strip = prim == 3 || prim == 5 || prim == 6 || prim == 8;
  return restart && strip && (index32 || restart_index <= 0xFFFFu);
}

// Guest (big-endian) vertex and index bytes. indexed: 16 / 32-bit indices from ib (an indexed draw without index
// bytes is partial); else the vertices [start, start + count). The host's index rules: 32-bit indices are masked
// to 24 bits on upload (CopyGuestIndicesToHost) and the restart test compares the MASKED value (the strip restart
// rewrite, BuildNativeTriangleFan); 16-bit indices compare the raw value; restart only where C1RestartEffective
// (a restart_index the masked value never reaches, e.g. 0xFFFFFFFF, restarts nothing: vertex 0xFFFFFF +
// base_vertex is fetched). Skipping fewer indices than the GPU (a 16-bit 0xFFFF the Vulkan restart drops while the
// guest restart index differs; incomplete fan / strip tails) only grows the box. Partial (an unreadable vertex /
// index, a negative vertex, more than max_scan indices): status kC1ScanPartial.
inline C1Bounds C1Scan(const uint8_t* vb, size_t vb_size, uint32_t stream_offset, uint32_t stride, uint32_t pos_offset,
                       bool indexed, const uint8_t* ib, size_t ib_size, bool index32, uint32_t start, uint32_t count,
                       int32_t base_vertex, uint32_t prim, bool restart, uint32_t restart_index,
                       uint64_t max_scan = kC1MaxScan) {
  C1Bounds b;
  for (int a = 0; a < 3; ++a) {
    b.mn[a] = 3.402823466e38f;
    b.mx[a] = -3.402823466e38f;
  }
  bool partial = false;
  const auto add = [&](int64_t vertex) {
    if (vertex < 0 || !stride) {
      partial = true;
      return;
    }
    const uint64_t off = uint64_t(stream_offset) + uint64_t(vertex) * stride + pos_offset;
    if (!vb || off + 12 > vb_size) {
      partial = true;
      return;
    }
    float p[3];
    bool finite = true;
    for (int a = 0; a < 3; ++a) {
      p[a] = C1LoadBeFloat(vb + off + a * 4);
      finite = finite && std::isfinite(p[a]);
    }
    if (!finite) {
      ++b.nonfinite;
      return;
    }
    for (int a = 0; a < 3; ++a) {
      b.mn[a] = std::min(b.mn[a], p[a]);
      b.mx[a] = std::max(b.mx[a], p[a]);
    }
    ++b.vertices;
  };
  const uint64_t n = std::min<uint64_t>(count, max_scan);
  partial |= n < count;
  if (indexed) {
    if (!ib || !ib_size) partial = true;  // (the host refuses it: index-bounds; never a box)
    const bool restart_eff = C1RestartEffective(restart, prim, index32, restart_index);
    const uint64_t element = index32 ? 4 : 2;
    for (uint64_t i = start; ib && i < uint64_t(start) + n; ++i) {
      if ((i + 1) * element > ib_size) {
        partial = true;
        break;
      }
      uint32_t index;
      if (index32) {
        index = (uint32_t(ib[i * 4]) << 24 | uint32_t(ib[i * 4 + 1]) << 16 | uint32_t(ib[i * 4 + 2]) << 8 |
                 uint32_t(ib[i * 4 + 3])) &
                kC1VertexIndexMask;
      } else {
        index = uint32_t(ib[i * 2]) << 8 | uint32_t(ib[i * 2 + 1]);
      }
      if (restart_eff && index == restart_index) continue;
      add(int64_t(base_vertex) + int64_t(index));
    }
  } else {
    for (uint64_t v = 0; v < n; ++v) add(int64_t(start) + int64_t(v));
  }
  b.status = partial ? kC1ScanPartial : (b.vertices || b.nonfinite) ? kC1ScanOk : kC1ScanEmpty;
  return b;
}

// --------------------------------------------------------------------------------------------- the forms --
enum C1Why : uint8_t {
  kC1Ok = 0,
  kC1A0Neg,          // a0 < 0: the shader addresses below c208 (or c255): never culled
  kC1ConstNonFinite, // a constant the position reads is not finite (0 * inf differs between GPU and CPU)
  kC1BoxNonFinite,   // the box is not finite (or the scanner saw a non-finite vertex: the caller's flag)
  kC1Range,          // magnitudes near fp32 overflow: the error model does not hold
  kC1BankShort,      // the bank does not hold every register the position reads
  kC1WhyCount
};
inline const char* C1WhyName(uint8_t w) {
  static const char* const kNames[] = {"ok", "a0neg", "constnf", "boxnf", "range", "bankshort"};
  return w < kC1WhyCount ? kNames[w] : "?";
}
enum C1Form : uint8_t { kC1FormX = 0, kC1FormY, kC1FormA, kC1FormW };
struct C1Forms {
  double g[4][3] = {}, h[4] = {};  // X, Y, A, Wc = g . p + h (exact real values of the shader's operations)
  // The error model's absolute matrices: |M_W| (row i = |c_i.xyz|), |t_W| = |c3.xyz|, |M_L| (row j = |c(60+j).xyz|),
  // |t_L| = |c63.xyz|, and |k| of each form (X, Y, A; Wc: x and y factors).
  double aw[3][3] = {}, atw[3] = {}, al[3][3] = {}, atl[3] = {};
  double kx = 0, ky = 0, ka = 0, kwx = 0, kwy = 0;
  int a0 = 0;
  float s[2] = {0, 0};
  uint8_t why = kC1Ok;
};

// The shader's a0 (fp32 as the GPU computes it: trunc, + 0.5, floor, clamp).
inline int C1Vs0A0(float c56y) {
  const float t = std::trunc(c56y);
  const float u = t + 0.5f;
  const float f = std::clamp(std::floor(u), -256.0f, 255.0f);
  return int(f);
}
// Highest register the position of a draw with this c56.y reads, plus one (the bank must hold that many).
inline uint32_t C1Vs0RegsNeeded(float c56y) {
  if (!std::isfinite(c56y)) return 64;
  const int a0 = C1Vs0A0(c56y);
  return (a0 >= 0 && a0 < 48) ? uint32_t(208 + a0 + 1) : 64u;
}

// regs: host floats, 4 per register, reg_count registers.
inline C1Forms C1Vs0Forms(const float* regs, uint32_t reg_count) {
  C1Forms f;
  if (!regs || reg_count < 64) {
    f.why = kC1BankShort;
    return f;
  }
  const auto R = [&](uint32_t r, uint32_t c) { return regs[r * 4 + c]; };
  const float c56y = R(56, 1);
  if (!std::isfinite(c56y)) {
    f.why = kC1ConstNonFinite;
    return f;
  }
  f.a0 = C1Vs0A0(c56y);
  if (f.a0 < 0) {
    f.why = kC1A0Neg;
    return f;
  }
  if (f.a0 < 48) {
    const uint32_t r = 208 + uint32_t(f.a0);
    if (reg_count <= r) {
      f.why = kC1BankShort;
      return f;
    }
    f.s[0] = R(r, 0);
    f.s[1] = R(r, 1);
  }
  // Every constant the position reads must be finite.
  bool finite = std::isfinite(f.s[0]) && std::isfinite(f.s[1]) && std::isfinite(R(57, 2)) && std::isfinite(R(57, 3));
  for (uint32_t r : {0u, 1u, 2u, 3u, 60u, 61u, 62u, 63u})
    for (uint32_t c = 0; c < 3; ++c) finite = finite && std::isfinite(R(r, c));
  if (!finite) {
    f.why = kC1ConstNonFinite;
    return f;
  }
  // World: W_j = sum_i p_i c_i.j + c3.j  ->  gw[j][i] = c_i.j, hw[j] = c3.j.
  double gw[3][3], hw[3];
  for (int j = 0; j < 3; ++j) {
    for (int i = 0; i < 3; ++i) {
      gw[j][i] = R(uint32_t(i), uint32_t(j));
      f.aw[j][i] = std::fabs(gw[j][i]);
    }
    hw[j] = R(3, uint32_t(j));
    f.atw[j] = std::fabs(hw[j]);
  }
  // Light: L_k = sum_j W_j c(60+j).k + c63.k.
  double gl[3][3], hl[3];
  for (int k = 0; k < 3; ++k) {
    for (int i = 0; i < 3; ++i) gl[k][i] = 0;
    hl[k] = R(63, uint32_t(k));
    for (int j = 0; j < 3; ++j) {
      const double m = R(60 + uint32_t(j), uint32_t(k));
      f.al[k][j] = std::fabs(m);
      for (int i = 0; i < 3; ++i) gl[k][i] += m * gw[j][i];
      hl[k] += m * hw[j];
    }
    f.atl[k] = std::fabs(R(63, uint32_t(k)));
  }
  const double cz = R(57, 2);
  const double kx = cz, ky = cz, ka = 0.5 * double(R(57, 3));
  const double kwx = cz * double(f.s[0]), kwy = cz * double(f.s[1]);
  f.kx = std::fabs(kx);
  f.ky = std::fabs(ky);
  f.ka = std::fabs(ka);
  f.kwx = std::fabs(kwx);
  f.kwy = std::fabs(kwy);
  for (int i = 0; i < 3; ++i) {
    f.g[kC1FormX][i] = kx * gl[0][i];
    f.g[kC1FormY][i] = ky * gl[1][i];
    f.g[kC1FormA][i] = ka * gl[2][i];
    f.g[kC1FormW][i] = kwx * gl[0][i] + kwy * gl[1][i];
  }
  f.h[kC1FormX] = kx * hl[0];
  f.h[kC1FormY] = ky * hl[1];
  f.h[kC1FormA] = ka * hl[2];
  f.h[kC1FormW] = 2.0 + kwx * hl[0] + kwy * hl[1];
  return f;
}

// ---------------------------------------------------------------------------------------------- the test --
enum C1Plane : uint8_t { kC1PlusX = 0, kC1MinusX, kC1PlusY, kC1MinusY, kC1Far, kC1WNeg, kC1PlaneCount };
inline const char* C1PlaneName(uint8_t p) {
  static const char* const kNames[] = {"+x", "-x", "+y", "-y", "z", "w"};
  return p < kC1PlaneCount ? kNames[p] : "?";
}
struct C1Params {
  bool z_test = true;               // C1ZTest: far plane allowed (no depth clamp, cvar on)
  double o_max = 1.0 / 1280.0;      // 1 / min(atlas width, height)
  double margin_rel = 1.0 / 1024.0; // the SH5 margin, times max|Wc|
  double fp_rel = 1.0 / 262144.0;   // 2^-18, times B
};
struct C1Result {
  bool outside = false;
  uint8_t why = kC1Ok;  // kC1Ok when tested
  uint8_t planes = 0;   // bit p: plane p separates the box
  uint8_t first = kC1PlaneCount;
  double max_w = 0, min_w = 0;          // Wc over the box
  double margin[kC1PlaneCount] = {};    // min over the box of the plane form (outside when > eps)
  double eps[kC1PlaneCount] = {};
};

// Plane p's form as (sign of X or Y or A, which form, sign of Wc): +x = X - Wc; -x = -X - Wc; +y (gl y = -(Y)):
// -Y - Wc; -y: Y - Wc; far: A - Wc; w < 0: -Wc.
inline C1Result C1Test(const C1Forms& f, const float mn[3], const float mx[3], const C1Params& prm) {
  C1Result r;
  if (f.why != kC1Ok) {
    r.why = f.why;
    return r;
  }
  for (int i = 0; i < 3; ++i)
    if (!std::isfinite(mn[i]) || !std::isfinite(mx[i]) || mn[i] > mx[i]) {
      r.why = kC1BoxNonFinite;
      return r;
    }
  double c[3], e[3], pm[3];
  for (int i = 0; i < 3; ++i) {
    c[i] = 0.5 * (double(mn[i]) + double(mx[i]));
    e[i] = 0.5 * (double(mx[i]) - double(mn[i]));
    pm[i] = std::max(std::fabs(double(mn[i])), std::fabs(double(mx[i])));
  }
  // Error bounds B (absolute composed matrices).
  double v[3], u[3];
  for (int j = 0; j < 3; ++j) v[j] = f.aw[j][0] * pm[0] + f.aw[j][1] * pm[1] + f.aw[j][2] * pm[2] + f.atw[j];
  for (int k = 0; k < 3; ++k) u[k] = f.al[k][0] * v[0] + f.al[k][1] * v[1] + f.al[k][2] * v[2] + f.atl[k];
  const double bx = f.kx * u[0], by = f.ky * u[1], ba = f.ka * u[2], bw = f.kwx * u[0] + f.kwy * u[1] + 2.0;
  const double big = 1e30;
  if (!(v[0] < big && v[1] < big && v[2] < big && u[0] < big && u[1] < big && u[2] < big && bx < big && by < big &&
        ba < big && bw < big)) {
    r.why = kC1Range;
    return r;
  }
  // Wc over the box.
  const auto value = [&](int form) {
    return f.g[form][0] * c[0] + f.g[form][1] * c[1] + f.g[form][2] * c[2] + f.h[form];
  };
  const auto spread = [&](const double g[3]) {
    return std::fabs(g[0]) * e[0] + std::fabs(g[1]) * e[1] + std::fabs(g[2]) * e[2];
  };
  const double w0 = value(kC1FormW), ws = spread(f.g[kC1FormW]);
  r.min_w = w0 - ws;
  r.max_w = w0 + ws;
  const double max_abs_w = std::max(std::fabs(r.min_w), std::fabs(r.max_w));
  const double common = prm.margin_rel * max_abs_w + 0x1p-100;
  const double o_term = prm.o_max * max_abs_w;
  struct P {
    int form;       // -1: none (w plane)
    double sign;    // of the X / Y / A form
    double b_first;
    bool o;
  };
  const P planes[kC1PlaneCount] = {{kC1FormX, 1.0, bx, true},  {kC1FormX, -1.0, bx, true},
                                   {kC1FormY, -1.0, by, true}, {kC1FormY, 1.0, by, true},
                                   {kC1FormA, 1.0, ba, false}, {-1, 0.0, 0.0, false}};
  for (uint8_t p = 0; p < kC1PlaneCount; ++p) {
    const P& q = planes[p];
    double g[3], h;
    for (int i = 0; i < 3; ++i) g[i] = (q.form >= 0 ? q.sign * f.g[q.form][i] : 0.0) - f.g[kC1FormW][i];
    h = (q.form >= 0 ? q.sign * f.h[q.form] : 0.0) - f.h[kC1FormW];
    const double mid = g[0] * c[0] + g[1] * c[1] + g[2] * c[2] + h;
    r.margin[p] = mid - spread(g);
    r.eps[p] = common + (q.o ? o_term : 0.0) + prm.fp_rel * (q.b_first + bw);
    if (p == kC1Far && !prm.z_test) continue;
    if (r.margin[p] > r.eps[p]) {
      r.planes |= uint8_t(1u << p);
      if (r.first == kC1PlaneCount) r.first = p;
    }
  }
  r.outside = r.planes != 0;
  return r;
}

}  // namespace quest_nd
