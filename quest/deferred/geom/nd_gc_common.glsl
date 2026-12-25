// Shared code of the GPU pre-binning cull passes nd_gc_{tape,tri,scan,write}.comp. Line for line
// the C++ mirrors: quest/deferred/nd_gcull_types.h (layouts, nd_gcf primitives), nd_slice_tape.h
// (NdTapeRunFloat), nd_gcull_rules.h (NdGcVertex, NdGcCullTriangle). Every float operation of the
// built modules is NoContraction (quest/tools/nd/spv_nocontract.py): the C++ mirror computes the
// same bits. Buffers through device addresses (uvec2); a pointer is made right before its one load
// or store.
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

layout(buffer_reference, std430, buffer_reference_align = 4) buffer NdW { uint v; };

// nd_gcull_types.h NdGcPush (88 bytes; tregs = pass T's register file).
layout(push_constant) uniform NdGcPushBlock {
  uvec2 entries;
  uvec2 tapes;
  uvec2 eyes;
  uvec2 xforms;
  uvec2 status;
  uvec2 chunks;
  uvec2 args;
  uvec2 arena;
  uvec2 dbg;
  uint entry_count;
  uint chunk_count;
  uvec2 tregs;
} pc;

// NdGcEntry byte offsets (nd_gcull_types.h kNdGcE*).
const uint kEIb = 0u, kEVb = 8u, kEBank = 16u, kETris = 40u, kEFlags = 44u, kEBaseVertex = 48u,
           kEVtxLimit = 52u, kEStride = 56u, kEOutBase = 60u, kEChunkBase = 64u, kEArgs = 68u,
           kEEyePair = 72u, kETape = 76u, kEBankSize01 = 80u, kEBankSize2 = 84u,
           kEFirstInstance = 88u, kEView = 92u, kERect = 108u;
const uint kEntryBytes = 128u, kXformBytes = 160u, kChunkBytes = 24u, kArgsBytes = 40u;
const uint kFlagIndex32 = 1u, kFlagEyeL = 2u, kFlagEyeR = 4u, kFlagFrontCcw = 128u,
           kFlagSingleSample = 256u, kFlagKeepAll = 4096u;

uvec2 NdAdd(uvec2 a, uint bytes) {
  uint carry;
  const uint lo = uaddCarry(a.x, bytes, carry);
  return uvec2(lo, a.y + carry);
}
uint NdLd(uvec2 base, uint off) { return NdW(NdAdd(base, off)).v; }
float NdLdF(uvec2 base, uint off) { return uintBitsToFloat(NdLd(base, off)); }
uvec2 NdLd2(uvec2 base, uint off) { return uvec2(NdLd(base, off), NdLd(base, off + 4u)); }
void NdSt(uvec2 base, uint off, uint v) { NdW(NdAdd(base, off)).v = v; }
bool NdNull(uvec2 a) { return a.x == 0u && a.y == 0u; }

uint NdEntryWord(uint e, uint off) { return NdLd(pc.entries, e * kEntryBytes + off); }

// ---- nd_gcf ----
const uint kBits1e30 = 0x7149F2CAu;
const uint kBitsDomainLo = 0x0D800000u;
const uint kBitsDomainHi = 0x71800000u;
const float kU21 = 4.76837158203125e-07;
const float kU19 = 1.9073486328125e-06;
const float kTiny = 7.52316384526264e-37;
const float kUp = 1.00000095367431640625;
const float kUp18 = 1.000003814697265625;
const float kDown22 = 0.99999976158142089844;
const float kPad22 = 2.384185791015625e-07;
const float kPad17 = 7.62939453125e-06;
const float kClipRel = 1.52587890625e-05;
const float kMargin = 0.078125;
const float kGuard = 16384.0;
const float kPUnit = 7.888609052210118e-31;
const float kWPad = 4.291534423828125e-06;  // 2^-18 + 2^-21
const float kPad20 = 9.5367431640625e-07;
const float kPad18 = 3.814697265625e-06;
const float kPad15 = 3.0517578125e-05;
const float kUp17 = 1.00000762939453125;

bool NdOk(float x) { return (floatBitsToUint(x) & 0x7FFFFFFFu) <= kBits1e30; }
bool NdFinite(float x) { return (floatBitsToUint(x) & 0x7F800000u) != 0x7F800000u; }
bool NdDenormal(float x) {
  const uint a = floatBitsToUint(x) & 0x7FFFFFFFu;
  return a != 0u && a < 0x00800000u;
}
bool NdDomain(float x) {
  const uint a = floatBitsToUint(x) & 0x7FFFFFFFu;
  return a >= kBitsDomainLo && a <= kBitsDomainHi;
}
float NdAbs(float x) { return uintBitsToFloat(floatBitsToUint(x) & 0x7FFFFFFFu); }
float NdMin(float a, float b) { return b < a ? b : a; }
float NdMax(float a, float b) { return a < b ? b : a; }
float NdRcp(float x) {
  const float a = NdAbs(x);
  float r = uintBitsToFloat(0x7EF311C3u - floatBitsToUint(a));
  for (int i = 0; i < 4; ++i) {
    const float t = a * r;
    const float u = 2.0 - t;
    r = r * u;
  }
  return x < 0.0 ? -r : r;
}
float NdRsqrt(float x) {
  const float h = 0.5 * x;
  float y = uintBitsToFloat(0x5F375A86u - (floatBitsToUint(x) >> 1));
  for (int i = 0; i < 3; ++i) {
    const float t = y * y;
    const float s = h * t;
    const float u = 1.5 - s;
    y = y * u;
  }
  return y;
}
float NdLo(float c, float e) {
  if (e == 0.0) return c;
  const float d = c - e;
  const float pad = NdAbs(d) * kPad22 + kTiny;
  return d - pad;
}
float NdHi(float c, float e) {
  if (e == 0.0) return c;
  const float d = c + e;
  const float pad = NdAbs(d) * kPad22 + kTiny;
  return d + pad;
}

// ---- nd_gcull_rules.h ----
struct NdVtx {
  float v[4];
  float e[4];
  bool ok;
};
struct NdView {
  float hx, ox, hy, oy;
  uint x0, x1, y0, y1;
  uint z_mode, cull;
  bool front_ccw, single_sample;
};

// One eye's xform: c[j][k] at 20 j + k floats, w at 80 + 20 j + k.
NdVtx NdGcVertex(uvec2 xf, float p[4]) {
  NdVtx o;
  o.ok = NdFinite(p[0]) && NdFinite(p[1]) && NdFinite(p[2]) && NdFinite(p[3]) && !NdDenormal(p[0]) &&
         !NdDenormal(p[1]) && !NdDenormal(p[2]) && !NdDenormal(p[3]);
  for (int j = 0; j < 4; ++j) {
    o.v[j] = 0.0;
    o.e[j] = 0.0;
  }
  if (!o.ok) return o;
  const float pm = NdMax(NdMax(NdAbs(p[0]), NdAbs(p[1])), NdMax(NdAbs(p[2]), NdAbs(p[3])));
  for (int j = 0; j < 4; ++j) {
    const uint cb = uint(j) * 20u, wb = 80u + uint(j) * 20u;
    const float c0 = NdLdF(xf, cb), c1 = NdLdF(xf, cb + 4u), c2 = NdLdF(xf, cb + 8u), c3 = NdLdF(xf, cb + 12u),
                c4 = NdLdF(xf, cb + 16u);
    const float w0 = NdLdF(xf, wb), w1 = NdLdF(xf, wb + 4u), w2 = NdLdF(xf, wb + 8u), w3 = NdLdF(xf, wb + 12u),
                w4 = NdLdF(xf, wb + 16u);
    const float v = ((c0 * p[0] + c1 * p[1]) + (c2 * p[2] + c3 * p[3])) + c4;
    const float ws = (w0 + w1) + (w2 + w3);
    const float e = ((ws * pm + w4) + kTiny) * kUp;
    o.v[j] = v;
    o.e[j] = e;
    o.ok = o.ok && NdOk(v) && NdOk(e);
  }
  return o;
}

bool NdAllBelow(NdVtx t0, NdVtx t1, NdVtx t2, float ax, float ay, float az, float aw, bool clip) {
  const float aa0 = NdAbs(ax), aa1 = NdAbs(ay), aa2 = NdAbs(az), aa3 = NdAbs(aw);
  NdVtx t[3] = NdVtx[3](t0, t1, t2);
  float slack = 0.0;
  if (clip) {
    for (int i = 0; i < 3; ++i) {
      const float s = ((aa0 * (NdAbs(t[i].v[0]) + t[i].e[0]) + aa1 * (NdAbs(t[i].v[1]) + t[i].e[1])) +
                       (aa2 * (NdAbs(t[i].v[2]) + t[i].e[2]) + aa3 * (NdAbs(t[i].v[3]) + t[i].e[3])));
      slack = NdMax(slack, s);
    }
    slack = (slack * kClipRel) * kUp18;
  }
  for (int i = 0; i < 3; ++i) {
    const float q0 = ax * t[i].v[0], q1 = ay * t[i].v[1], q2 = az * t[i].v[2], q3 = aw * t[i].v[3];
    const float l = (q0 + q1) + (q2 + q3);
    const float s = (aa0 * t[i].e[0] + aa1 * t[i].e[1]) + (aa2 * t[i].e[2] + aa3 * t[i].e[3]);
    const float mag = (NdAbs(q0) + NdAbs(q1)) + (NdAbs(q2) + NdAbs(q3));
    const float upper = ((l + s) + (kPad20 * (mag + s) + kTiny)) + slack;
    if (!(upper < 0.0)) return false;
  }
  return true;
}
bool NdOutsideRect(NdView v, NdVtx t0, NdVtx t1, NdVtx t2, bool clip) {
  if (v.x1 <= v.x0 || v.y1 <= v.y0) return true;
  const float left = (float(v.x0) + 0.5) - kMargin, right = (float(v.x1) - 0.5) + kMargin;
  const float top = (float(v.y0) + 0.5) - kMargin, bottom = (float(v.y1) - 0.5) + kMargin;
  return NdAllBelow(t0, t1, t2, v.hx, 0.0, 0.0, v.ox - left, clip) ||
         NdAllBelow(t0, t1, t2, -v.hx, 0.0, 0.0, right - v.ox, clip) ||
         NdAllBelow(t0, t1, t2, 0.0, v.hy, 0.0, v.oy - top, clip) ||
         NdAllBelow(t0, t1, t2, 0.0, -v.hy, 0.0, bottom - v.oy, clip);
}
bool NdNoClip(NdVtx p, uint z_mode) {
  const float wl = NdLo(p.v[3], p.e[3]);
  if (!(wl > 0.0)) return false;
  if (!(NdHi(NdAbs(p.v[0]), p.e[0]) <= wl && NdHi(NdAbs(p.v[1]), p.e[1]) <= wl)) return false;
  if (z_mode == 1u) return NdLo(p.v[2], p.e[2]) >= 0.0 && NdHi(p.v[2], p.e[2]) <= wl;
  if (z_mode == 2u) return NdHi(NdAbs(p.v[2]), p.e[2]) <= wl;
  return true;
}
// Fb interval (lo, hi); ok cleared when no bound.
vec2 NdFb(float c, float ce, float w, float we, float h, float o, inout bool ok) {
  const float cl = NdLo(c, ce), ch = NdHi(c, ce), wl = NdLo(w, we), wh = NdHi(w, we);
  if (!NdDomain(wl) || !NdDomain(wh)) {
    ok = false;
    return vec2(0.0);
  }
  const float rl = NdRcp(wl), rh = NdRcp(wh);
  const float q0 = cl * rl, q1 = cl * rh, q2 = ch * rl, q3 = ch * rh;
  const float dl = NdMin(NdMin(q0, q1), NdMin(q2, q3)), dh = NdMax(NdMax(q0, q1), NdMax(q2, q3));
  float lo = o + h * dl, hi = o + h * dh;
  if (lo > hi) {
    const float s = lo;
    lo = hi;
    hi = s;
  }
  const float slack = kMargin + (NdAbs(o) + NdAbs(h) * NdMax(NdAbs(dl), NdAbs(dh))) * kPad17;
  if (!NdOk(lo) || !NdOk(hi) || !NdOk(slack)) ok = false;
  return vec2(lo - slack, hi + slack);
}
vec2 NdSubOut(vec2 p, vec2 q) {
  const float lo = p.x - q.y, hi = p.y - q.x;
  const float pl = (NdAbs(p.x) + NdAbs(q.y)) * kPad22, ph = (NdAbs(p.y) + NdAbs(q.x)) * kPad22;
  return vec2(lo - pl, hi + ph);
}
vec2 NdMulIv(vec2 a, vec2 b) {
  const float p0 = a.x * b.x, p1 = a.x * b.y, p2 = a.y * b.x, p3 = a.y * b.y;
  return vec2(NdMin(NdMin(p0, p1), NdMin(p2, p3)), NdMax(NdMax(p0, p1), NdMax(p2, p3)));
}
// nd_tri_cull.h reason codes: 0 keep, 1 behind, 3 window (merged rectangle), 4 depth, 5 back, 6 small.
uint NdGcCullTriangle(NdView view, NdVtx t0, NdVtx t1, NdVtx t2) {
  if (!t0.ok || !t1.ok || !t2.ok) return 0u;
  const bool clip = !(NdNoClip(t0, view.z_mode) && NdNoClip(t1, view.z_mode) && NdNoClip(t2, view.z_mode));
  if (NdAllBelow(t0, t1, t2, 0.0, 0.0, 0.0, 1.0, clip)) return 1u;
  if (NdOutsideRect(view, t0, t1, t2, clip)) return 3u;
  if (view.z_mode == 1u && NdAllBelow(t0, t1, t2, 0.0, 0.0, 1.0, 0.0, clip)) return 4u;
  if (view.z_mode == 2u && NdAllBelow(t0, t1, t2, 0.0, 0.0, 1.0, 1.0, clip)) return 4u;
  if (view.z_mode != 0u && NdAllBelow(t0, t1, t2, 0.0, 0.0, -1.0, 1.0, clip)) return 4u;
  NdVtx t[3] = NdVtx[3](t0, t1, t2);
  for (int i = 0; i < 3; ++i)
    if (!(NdLo(t[i].v[3], t[i].e[3]) > 0.0)) return 0u;
  vec2 x[3], y[3];
  bool fb_ok = true, guard = true, inside = true;
  const float vx0 = view.ox - NdAbs(view.hx), vx1 = view.ox + NdAbs(view.hx);
  const float vy0 = view.oy - NdAbs(view.hy), vy1 = view.oy + NdAbs(view.hy);
  for (int i = 0; i < 3; ++i) {
    x[i] = NdFb(t[i].v[0], t[i].e[0], t[i].v[3], t[i].e[3], view.hx, view.ox, fb_ok);
    y[i] = NdFb(t[i].v[1], t[i].e[1], t[i].v[3], t[i].e[3], view.hy, view.oy, fb_ok);
    guard = guard && NdAbs(x[i].x) < kGuard && NdAbs(x[i].y) < kGuard && NdAbs(y[i].x) < kGuard &&
            NdAbs(y[i].y) < kGuard;
    inside = inside && x[i].x >= vx0 && x[i].y <= vx1 && y[i].x >= vy0 && y[i].y <= vy1;
    const float wl = NdLo(t[i].v[3], t[i].e[3]), zl = NdLo(t[i].v[2], t[i].e[2]), zh = NdHi(t[i].v[2], t[i].e[2]);
    if (view.z_mode == 1u) inside = inside && zl > 0.0 && wl > zh;
    if (view.z_mode == 2u) inside = inside && wl > -zl && wl > zh;
  }
  guard = guard && fb_ok;
  if (view.cull != 0u && inside && guard) {
    const vec2 a = NdSubOut(x[1], x[0]), b = NdSubOut(y[2], y[0]);
    const vec2 c = NdSubOut(x[2], x[0]), d = NdSubOut(y[1], y[0]);
    const vec2 ab = NdMulIv(a, b), cd = NdMulIv(c, d);
    const float slack = kPad18 * (NdMax(NdAbs(ab.x), NdAbs(ab.y)) + NdMax(NdAbs(cd.x), NdAbs(cd.y)));
    const float s_lo = (ab.x - cd.y) - slack, s_hi = (ab.y - cd.x) + slack;
    int sign = 0;
    if (s_lo > 0.0) sign = 1;
    if (s_hi < 0.0) sign = -1;
    if (sign != 0) {
      const bool front = view.front_ccw ? sign < 0 : sign > 0;
      if ((view.cull == 1u && !front) || (view.cull == 2u && front)) return 5u;
    }
  }
  if (view.single_sample && guard) {
    float xmin = NdMin(NdMin(x[0].x, x[1].x), x[2].x), xmax = NdMax(NdMax(x[0].y, x[1].y), x[2].y);
    float ymin = NdMin(NdMin(y[0].x, y[1].x), y[2].x), ymax = NdMax(NdMax(y[0].y, y[1].y), y[2].y);
    if (clip) {
      float wmin = 3.0e38, wmax = 0.0, cx = 0.0, cy = 0.0, dx = 0.0, dy = 0.0;
      for (int i = 0; i < 3; ++i) {
        wmin = NdMin(wmin, NdLo(t[i].v[3], t[i].e[3]));
        wmax = NdMax(wmax, NdHi(t[i].v[3], t[i].e[3]));
        cx = NdMax(cx, NdHi(NdAbs(t[i].v[0]), t[i].e[0]));
        cy = NdMax(cy, NdHi(NdAbs(t[i].v[1]), t[i].e[1]));
        dx = NdMax(dx, NdMax(NdAbs(x[i].x - view.ox), NdAbs(x[i].y - view.ox)));
        dy = NdMax(dy, NdMax(NdAbs(y[i].x - view.oy), NdAbs(y[i].y - view.oy)));
      }
      if (!NdDomain(wmin)) return 0u;
      const float rw = NdRcp(wmin) * kUp18;
      const float sx = ((kPad15 * (NdAbs(view.hx) * cx + dx * wmax)) * rw) * kUp17;
      const float sy = ((kPad15 * (NdAbs(view.hy) * cy + dy * wmax)) * rw) * kUp17;
      if (!NdOk(sx) || !NdOk(sy)) return 0u;
      xmin = xmin - sx;
      xmax = xmax + sx;
      ymin = ymin - sy;
      ymax = ymax + sy;
    }
    if (ceil(xmin - 0.5) > floor(xmax - 0.5) || ceil(ymin - 0.5) > floor(ymax - 0.5)) return 6u;
  }
  return 0u;
}

// ---- entries, chunks, indices ----
// The entry owning chunk c: the last entry whose chunk_base <= c (entries in chunk order).
uint NdEntryOfChunk(uint c) {
  uint lo = 0u, hi = pc.entry_count - 1u;
  while (lo < hi) {
    const uint mid = (lo + hi + 1u) >> 1;
    if (NdEntryWord(mid, kEChunkBase) <= c) lo = mid; else hi = mid - 1u;
  }
  return lo;
}
// Index k (0..2) of triangle t of an entry (16-bit: the aligned word around it).
uint NdIndex(uvec2 ib, bool index32, uint t, uint k) {
  const uint i = 3u * t + k;
  if (index32) return NdLd(ib, 4u * i);
  const uvec2 a = NdAdd(ib, 2u * i);
  const uint word = NdW(uvec2(a.x & ~3u, a.y)).v;
  return (a.x & 2u) != 0u ? word >> 16 : word & 0xFFFFu;
}
uint NdRightRegion(uint tris, bool index32) {
  const uint n = 3u * tris;
  return index32 ? n : (n + 1u) & ~1u;
}
