// HIZ CULL prototype: pure logic, std only. Included by the title (quest/hiz/hiz_cull_title.inc inside
// gta4_native_hooks.cpp), the channel (quest/hiz/hiz_xr.inc via hiz_shared.h), the recorder (quest/hiz/hiz_rec.inc: the
// eye schedule, the trip limits, the published frame) and the host tests (quest/hiz/tests/hiz_cull_tests.cpp).
//
// The rule (design §2): a G-buffer (phase 31) model command is hidden in frame c only when, in BOTH eyes, its box is
// behind the conservative depth of an OLDER frame p (the latest published pyramid of that eye, tested with frame p's
// own camera) even after the "sweep": the box's rays from the CURRENT eye position E_c, cut at a depth z_t just in
// front of the nearest surface of the rectangle, must stay inside a rectangle whose every texel holds a surface
// between z_t and the box (two channels per texel: far = MIN raw, near = MAX raw). The verdict must hold on K
// distinct pyramid pairs in a row (hysteresis); any visible verdict shows the command in the same frame. Every
// unknown (no pyramid, too old, camera cut, eye moved too far, loading, cutscene, outside the eye's image or window,
// box at the camera plane, a near occluder, a table overflow) is VISIBLE. The oracle tests every command again when
// the frame's own pyramid arrives (the census test, quest_hiz::TestEntry) and counts true / false / missed hides.
//
// Conventions as quest/hiz/hiz_logic.h: reversed-Z raw depth (1 near, 0 far / sky), row-vector matrices, pixel row 0
// at the top. Mutants for the host tests: -DHIZ_CULL_MUTANT=n (1 no sweep, 2 the left eye's position for both eyes, 3 near channel
// replaced by far, 4 frame p+1's camera with pyramid p, 5 streak never reset, 6 streak grows without a new pyramid).
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "hiz_logic.h"

#ifndef HIZ_CULL_MUTANT
#define HIZ_CULL_MUTANT 0
#endif

namespace quest_hiz_cull {

using quest_hiz::kEps;
using quest_hiz::kMaxL0;
using quest_hiz::kMinW;
using quest_hiz::kPadPx;
using quest_hiz::L0;
using quest_hiz::Mat4;
using quest_hiz::Pose;
using quest_hiz::Pyramid;
using quest_hiz::Rect;
using quest_hiz::Vec3;

inline constexpr uint32_t kTable = 4096;          // open addressing slots (power of two)
inline constexpr uint32_t kTableMaxLoad = 3072;   // above this a new command is not entered (counted 'full', visible)
inline constexpr uint32_t kEvict = 16;            // an entry not seen for this many frames is dropped
inline constexpr uint32_t kCamRing = 16;          // title cameras by frame key
inline constexpr uint32_t kTotRing = 32;          // per-frame phase-31 totals by frame key (oracle denominators)
inline constexpr uint32_t kKMax = 64;
inline constexpr float kBiasM = 0.25f;            // constant part of the depth margin (plus beta)
inline constexpr float kCutM = 3.0f;              // camera jump per frame -> cut
inline constexpr float kCutProj = 0.01f;          // P00 / P11 relative change -> cut
inline constexpr float kAhead = 0.5f;             // eye moved ahead past this share of the occluder distance -> visible
inline constexpr float kZt = 0.95f;               // the sweep cut depth as a share of the nearest occluder
inline constexpr uint32_t kTruthEvery = 8;        // alternating eyes: both eyes on every 8th frame (oracle frames)
inline constexpr uint32_t kCullRing = 4;          // published frames kept in the channel

// gta4_quest_hiz_cull_flags
enum Flag : uint32_t {
  kFlagAlternate = 1,  // the pass renders one eye per frame (both on every 8th)
  kFlagOneEye = 2,     // RESERVED (design §2.4: off-screen in one eye + hidden in the other); not built
  kFlagNoSweep = 4,    // mode 1 only: the plain lagged test without the sweep (the sweep's contribution)
  kFlagSkeleton = 16,  // the pass fetches one pixel per texel (its fixed cost); such frames are never used
};
inline constexpr uint32_t kPassOn = 0x100u;   // quest_xr::HizCullWant word: kPassOn | pass flags
inline constexpr uint32_t kPassFlags = kFlagAlternate | kFlagSkeleton;

// CullDepth::flags
inline constexpr uint32_t kDepthWindowed = quest_hiz::kDepthWindowed;  // 1
inline constexpr uint32_t kDepthSkeleton = 2u;

struct Params {
  uint32_t mode = 0;  // 0 off, 1 shadow (decide + count, never hide), 2 hide, 3 hide on odd half seconds only
  uint32_t k = 4;
  float zmin = 3.0f, bias = kBiasM, beta = 0.02f, pad = 4.0f;
  uint32_t age = 6;
  float dmax = 8.0f, min_px = 0.0f;
  uint32_t flags = 0;
};
// The cvars as set (0 = built-in value).
inline Params ParamsOf(uint32_t mode, uint32_t k, uint32_t zmin_cm, uint32_t bias_pm, uint32_t pad_px, uint32_t age,
                       uint32_t dmax_cm, uint32_t min_px, uint32_t flags) {
  Params p;
  p.mode = std::min(mode, 3u);
  p.k = k ? std::min(k, kKMax) : 4u;
  p.zmin = zmin_cm ? float(zmin_cm) * 0.01f : 3.0f;
  p.beta = bias_pm ? float(bias_pm) * 0.001f : 0.02f;
  p.pad = pad_px ? std::max(float(pad_px), kPadPx) : 4.0f;
  p.age = age ? std::min(age, quest_hiz::kMaxLag) : 6u;
  p.dmax = dmax_cm ? float(dmax_cm) * 0.01f : 8.0f;
  p.min_px = float(min_px);
  p.flags = flags;
  if (p.mode >= 2) p.flags &= ~uint32_t(kFlagNoSweep);  // the plain test never hides
  return p;
}

// Which eyes the pass renders for a frame tag (bit 0 left, bit 1 right).
inline uint32_t PassEyes(uint32_t tag, uint32_t pass_flags) {
  if (!(pass_flags & kFlagAlternate) || tag % kTruthEvery == 0) return 3u;
  return (tag & 1u) ? 2u : 1u;
}

// The pass' GPU-hang safety: one pass above `once` or 3 in a row above once / 2 latch it off for the launch.
inline constexpr uint32_t kTripUsDefault = 2000;
inline quest_hiz::TripLimits CullTripOf(uint32_t once_us) {
  quest_hiz::TripLimits l;
  const uint32_t us = once_us >= 200 && once_us <= 20000 ? once_us : kTripUsDefault;
  l.once_ns = uint64_t(us) * 1000;
  l.slow_ns = l.once_ns / 2;
  l.run = quest_hiz::kTripRun;
  return l;
}

// One published frame of the cull pass: the eyes in `eyes`, both channels of level 0.
struct CullDepth {
  uint32_t seq = 0, tag = 0, eyes = 0, flags = 0;
  uint32_t sw = 0, sh = 0;
  L0 l0;
  Rect win[2];
  uint32_t gpu_ns = 0;
  float far[2][kMaxL0 * kMaxL0] = {};   // MIN raw of the footprint (the farthest surface); unknown = 0
  float near[2][kMaxL0 * kMaxL0] = {};  // MAX raw of the footprint (the nearest surface); unknown = 1
};
// Copies the header and only the used part of the channels (the struct is 256 KB).
inline void CopyDepth(const CullDepth& a, CullDepth* b) {
  b->seq = a.seq, b->tag = a.tag, b->eyes = a.eyes, b->flags = a.flags, b->sw = a.sw, b->sh = a.sh, b->l0 = a.l0;
  b->win[0] = a.win[0], b->win[1] = a.win[1], b->gpu_ns = a.gpu_ns;
  const size_t n = std::min<size_t>(size_t(a.l0.w) * a.l0.h, size_t(kMaxL0) * kMaxL0);
  for (int e = 0; e < 2; ++e)
    if (a.eyes & (1u << e)) {
      std::copy(a.far[e], a.far[e] + n, b->far[e]);
      std::copy(a.near[e], a.near[e] + n, b->near[e]);
    }
}

// The channel's ring (quest/hiz/hiz_xr.inc holds one under its mutex): published frames by sequence number; the
// title asks for the oldest frame newer than the last one it took (frames overwritten meanwhile are skipped).
class CullRing {
 public:
  void Publish(const CullDepth& d) {
    if (!ring_) ring_ = std::make_unique<CullDepth[]>(kCullRing);
    const uint32_t n = ++seq_;
    CullDepth& s = ring_[n % kCullRing];
    CopyDepth(d, &s);
    s.seq = n;
  }
  // false: nothing newer than `after`. *skipped: frames lost to overwriting.
  bool CopyNewer(uint32_t after, CullDepth* out, uint32_t* skipped = nullptr) const {
    if (!ring_ || !out || seq_ <= after) return false;
    const uint32_t oldest = seq_ >= kCullRing ? seq_ - kCullRing + 1 : 1u;
    const uint32_t want = std::max(after + 1, oldest);
    const CullDepth& s = ring_[want % kCullRing];
    if (s.seq != want) return false;
    CopyDepth(s, out);
    if (skipped) *skipped = want - (after + 1);
    return true;
  }
  uint32_t seq() const { return seq_; }

 private:
  std::unique_ptr<CullDepth[]> ring_;
  uint32_t seq_ = 0;
};

// The host reference of hiz_l0x.comp: both channels of one level-0 texel. Outside the window or a NaN / negative
// pixel: unknown (far 0, near 1).
struct Texel2 {
  float far = 0.0f, near = 1.0f;
};
inline Texel2 L0Texel2(const float* src, uint32_t sw, uint32_t sh, uint32_t f, const Rect& win, uint32_t tx,
                       uint32_t ty) {
  const int32_t x0 = int32_t(tx * f), y0 = int32_t(ty * f);
  const int32_t x1 = std::min(x0 + int32_t(f), int32_t(sw)), y1 = std::min(y0 + int32_t(f), int32_t(sh));
  if (!(x0 >= win.x0 && y0 >= win.y0 && x1 <= win.x1 && y1 <= win.y1)) return Texel2{};
  float lo = 1.0f, hi = 0.0f;
  for (int32_t y = y0; y < y1; ++y)
    for (int32_t x = x0; x < x1; ++x) {
      const float d = src[size_t(y) * sw + size_t(x)];
      const bool ok = d >= 0.0f;
      lo = ok ? std::min(lo, d) : 0.0f;
      hi = ok ? std::max(hi, d) : 1.0f;
    }
  return Texel2{lo, hi};
}

// The MAX pyramid (the near channel): the same shape as quest_hiz::Pyramid::Build, MAX instead of MIN.
inline void BuildMax(Pyramid& p, const float* l0, uint32_t w0, uint32_t h0) {
  size_t total = 0;
  uint32_t cw = w0, ch = h0;
  p.levels = 0;
  for (; p.levels < quest_hiz::kLevels; ++p.levels) {
    p.w[p.levels] = cw, p.h[p.levels] = ch, p.off[p.levels] = uint32_t(total);
    total += size_t(cw) * ch;
    if (cw == 1 && ch == 1) {
      ++p.levels;
      break;
    }
    cw = (cw + 1) / 2, ch = (ch + 1) / 2;
  }
  p.data.assign(total, 1.0f);
  std::copy(l0, l0 + size_t(w0) * h0, p.data.begin());
  for (uint32_t l = 1; l < p.levels; ++l) {
    const float* a = p.data.data() + p.off[l - 1];
    float* q = p.data.data() + p.off[l];
    const uint32_t pw = p.w[l - 1], ph = p.h[l - 1];
    for (uint32_t y = 0; y < p.h[l]; ++y)
      for (uint32_t x = 0; x < p.w[l]; ++x) {
        const uint32_t xa = 2 * x, ya = 2 * y, xb = std::min(xa + 1, pw - 1), yb = std::min(ya + 1, ph - 1);
        q[y * p.w[l] + x] = std::max(std::max(a[ya * pw + xa], a[ya * pw + xb]), std::max(a[yb * pw + xa], a[yb * pw + xb]));
      }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Camera of one frame: both eyes' world -> clip (quest_hiz::MakeCamera), the raw <-> clip.w mapping of the
// projection (raw = ra + rb / w; perspective only) and both eyes' world positions.

struct CullCam {
  bool ok = false;
  uint32_t key = 0;
  Mat4 w2c[2];
  float ra = 0.0f, rb = 0.0f;
  Vec3 eye[2];
  float p00 = 0.0f, p11 = 0.0f;
};

inline float Dist(Vec3 a, Vec3 b) {
  const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
  return std::sqrt(x * x + y * y + z * z);
}

// view / proj: the guest's row-major 4x4 (row-vector: v = [x y z 1] * view, clip = v * proj). Refused (ok = false)
// unless clip.z / clip.w depend on view z only, the raw mapping is decreasing in w (reversed-Z) and the view's 3x3
// is orthonormal (the eye position is then -t * R^T).
inline CullCam MakeCullCam(const float view[16], const float proj[16], float ipd) {
  CullCam c;
  for (int i = 0; i < 16; ++i)
    if (!std::isfinite(view[i]) || !std::isfinite(proj[i])) return c;
  if (!std::isfinite(ipd)) return c;
  const float tiny = 1e-6f;
  if (std::fabs(proj[2]) > tiny || std::fabs(proj[3]) > tiny || std::fabs(proj[6]) > tiny || std::fabs(proj[7]) > tiny ||
      !(std::fabs(proj[11]) > tiny))
    return c;
  const float ra = proj[10] / proj[11], rb = proj[14] - proj[10] * proj[15] / proj[11];
  if (!(rb > 0.0f) || !std::isfinite(ra + rb)) return c;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      const float d = view[i * 4] * view[j * 4] + view[i * 4 + 1] * view[j * 4 + 1] + view[i * 4 + 2] * view[j * 4 + 2];
      if (std::fabs(d - (i == j ? 1.0f : 0.0f)) > 2e-3f) return c;
    }
  const quest_hiz::Camera cam = quest_hiz::MakeCamera(view, proj, ipd);
  c.w2c[0] = cam.w2c[0], c.w2c[1] = cam.w2c[1];
  c.ra = ra, c.rb = rb;
  const float t[3] = {view[12], view[13], view[14]};
  float e[3];
  for (int i = 0; i < 3; ++i) e[i] = -(t[0] * view[i * 4] + t[1] * view[i * 4 + 1] + t[2] * view[i * 4 + 2]);
  c.eye[0] = {e[0], e[1], e[2]};
  // the right eye: clip' = clip - ipd * P[row 0] = (v - ipd * e_x) * P -> the eye sits at +ipd along view x
  c.eye[1] = {e[0] + ipd * view[0], e[1] + ipd * view[4], e[2] + ipd * view[8]};
  c.p00 = proj[0], c.p11 = proj[5];
  c.ok = true;
  return c;
}

inline void ClipOf(const Mat4& m, Vec3 w, float out[4]) {
  for (int c = 0; c < 4; ++c) out[c] = w.x * m.m[0][c] + w.y * m.m[1][c] + w.z * m.m[2][c] + m.m[3][c];
}

// The 8 world corners of the model-space box [lo, hi] (false: not a box).
inline bool Corners(const Pose& pose, Vec3 lo, Vec3 hi, Vec3 out[8]) {
  if (!(lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z) || !std::isfinite(lo.x + lo.y + lo.z + hi.x + hi.y + hi.z))
    return false;
  for (int corner = 0; corner < 8; ++corner) {
    out[corner] = quest_sdc_vis::ToWorld(pose, {corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y,
                                                corner & 4 ? hi.z : lo.z});
    if (!std::isfinite(out[corner].x + out[corner].y + out[corner].z)) return false;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// One eye: the swept test (design §2.3).

struct EyeIn {
  const Pyramid* far = nullptr;   // MIN pyramid of frame p
  const Pyramid* near = nullptr;  // MAX pyramid of frame p
  L0 l0;
  uint32_t sw = 0, sh = 0;
  Rect win;
  const Mat4* m = nullptr;        // frame p's world -> clip of this eye
  float ra = 0.0f, rb = 0.0f;     // frame p's raw mapping
  Vec3 ec;                        // this eye's CURRENT world position
};

enum Stage : uint8_t {
  kSHidden = 0,
  kSNearPlane,  // a corner at / behind the camera plane of frame p
  kSOff,        // the rectangle misses the image (off-screen in frame p)
  kSOutside,    // the rectangle leaves the image or the eye window
  kSBig,        // a rectangle larger than a quarter of the eye
  kSSmall,      // smaller than gta4_quest_hiz_cull_min_px
  kSPlain,      // the plain lagged test failed (some texel holds a surface at / behind the box)
  kSZmin,       // a surface nearer than Z_min in the rectangle (cabin, hands, a car alongside)
  kSAhead,      // the eye moved past half the occluder distance
  kSSweepOut,   // the swept rectangle leaves the image / window
  kSNearR1,     // a surface nearer than the cut in the swept rectangle (after one retry)
  kSFarR1,      // the swept rectangle has a texel with a surface at / behind the box
  kStageCount
};

struct TexRange {
  uint32_t l = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool operator==(const TexRange& o) const { return l == o.l && x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1; }
};
// The texels of pixel rectangle r (inside the image) at the first level where it spans < 4 texels (TestEye's rule).
inline TexRange RangeOf(const Rect& r, uint32_t f, uint32_t levels) {
  const uint32_t tx0 = uint32_t(r.x0) / f, tx1 = uint32_t(r.x1 - 1) / f;
  const uint32_t ty0 = uint32_t(r.y0) / f, ty1 = uint32_t(r.y1 - 1) / f;
  uint32_t l = 0;
  while (l + 1 < levels && ((tx1 >> l) - (tx0 >> l) >= 4 || (ty1 >> l) - (ty0 >> l) >= 4)) ++l;
  return TexRange{l, tx0 >> l, ty0 >> l, tx1 >> l, ty1 >> l};
}
inline float MinOver(const Pyramid& p, const TexRange& t) {
  float m = 1e30f;
  for (uint32_t y = t.y0; y <= t.y1; ++y)
    for (uint32_t x = t.x0; x <= t.x1; ++x) m = std::min(m, p.At(t.l, x, y));
  return m;
}
inline float MaxOver(const Pyramid& p, const TexRange& t) {
  float m = -1e30f;
  for (uint32_t y = t.y0; y <= t.y1; ++y)
    for (uint32_t x = t.x0; x <= t.x1; ++x) m = std::max(m, p.At(t.l, x, y));
  return m;
}

struct PxBox {
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
  void Add(const float c[4], uint32_t sw, uint32_t sh) {
    const float inv = 1.0f / c[3];
    const float px = (c[0] * inv * 0.5f + 0.5f) * float(sw), py = (0.5f - c[1] * inv * 0.5f) * float(sh);
    x0 = std::min(x0, px), x1 = std::max(x1, px), y0 = std::min(y0, py), y1 = std::max(y1, py);
  }
};
// Outward-rounded, padded; false when not finite.
inline bool ToRect(const PxBox& b, float pad, Rect* r) {
  if (!std::isfinite(b.x0 + b.x1 + b.y0 + b.y1)) return false;
  const float lim = 1e6f;
  *r = Rect{int32_t(std::floor(std::max(b.x0 - pad, -lim))), int32_t(std::floor(std::max(b.y0 - pad, -lim))),
            int32_t(std::ceil(std::min(b.x1 + pad, lim))), int32_t(std::ceil(std::min(b.y1 + pad, lim)))};
  return true;
}
inline bool Inside(const Rect& r, const Rect& w) {
  return !r.Empty() && r.x0 >= w.x0 && r.y0 >= w.y0 && r.x1 <= w.x1 && r.y1 <= w.y1;
}

struct SweepOut {
  Stage stage = kSNearPlane;
  bool plain = false;  // the plain lagged test (step 3) passed
  Rect r0;
};

inline SweepOut TestEyeSwept(const Vec3 corners[8], const EyeIn& in, const Params& p, bool sweep) {
  SweepOut o;
  const auto raw_of_w = [&](float w) { return in.ra + in.rb / w; };
  const auto w_of_raw = [&](float r) { return r - in.ra > 0.0f ? in.rb / (r - in.ra) : 1e30f; };
  // 1. corners in frame p's clip space
  float clip[8][4];
  float wn = 1e30f;
  PxBox box;
  for (int i = 0; i < 8; ++i) {
    ClipOf(*in.m, corners[i], clip[i]);
    if (!(clip[i][3] > kMinW) || !std::isfinite(clip[i][0] + clip[i][1])) return o;  // kSNearPlane
    wn = std::min(wn, clip[i][3]);
    box.Add(clip[i], in.sw, in.sh);
  }
  // 2. the rectangle must lie inside the image and the eye window (what is outside is unknown)
  Rect r0;
  if (!ToRect(box, p.pad, &r0)) return o;
  o.r0 = r0;
  const Rect image{0, 0, int32_t(in.sw), int32_t(in.sh)};
  if (quest_hiz::Intersect(r0, image).Empty()) return o.stage = kSOff, o;
  if (!Inside(r0, in.win)) return o.stage = kSOutside, o;
  const uint64_t quarter = uint64_t(in.sw) * in.sh / 4;
  if (uint64_t(r0.x1 - r0.x0) * uint64_t(r0.y1 - r0.y0) > quarter) return o.stage = kSBig, o;
  if (p.min_px > 0.0f && float(std::max(r0.x1 - r0.x0, r0.y1 - r0.y0)) < p.min_px) return o.stage = kSSmall, o;
  // 3. the plain lagged test with the depth margin
  const float wt = (wn - p.bias) / (1.0f + p.beta);
  if (!(wt > kMinW)) return o.stage = kSPlain, o;
  const float rt = raw_of_w(wt);
  const TexRange t0 = RangeOf(r0, in.l0.f, in.far->levels);
  if (!(rt + kEps < MinOver(*in.far, t0))) return o.stage = kSPlain, o;
  o.plain = true;
  if (!sweep || HIZ_CULL_MUTANT == 1) return o.stage = kSHidden, o;
  // 4. the nearest surface in the rectangle
#if HIZ_CULL_MUTANT == 3
  const Pyramid& near = *in.far;
#else
  const Pyramid& near = *in.near;
#endif
  float zocc = w_of_raw(MaxOver(near, t0));
  if (zocc < p.zmin) return o.stage = kSZmin, o;
  float ce[4];
  ClipOf(*in.m, in.ec, ce);
  if (!std::isfinite(ce[0] + ce[1] + ce[2] + ce[3])) return o.stage = kSAhead, o;
  const float we = ce[3];
  for (int pass = 0; pass < 2; ++pass) {
    // 5. the eye must stay well in front of the occluder
    if (we > kAhead * zocc) return o.stage = kSAhead, o;
    // 6. the rays E_c -> corner cut at depth z_t (clip is linear in the world point: no new matrix products)
    const float zt = kZt * zocc;
    PxBox swept = box;
    for (int i = 0; i < 8; ++i) {
      const float t = (clip[i][3] - zt) / (clip[i][3] - we);
      float q[4];
      for (int c = 0; c < 4; ++c) q[c] = clip[i][c] + t * (ce[c] - clip[i][c]);
      q[3] = zt;
      swept.Add(q, in.sw, in.sh);
    }
    Rect r1;
    if (!ToRect(swept, p.pad, &r1) || !Inside(r1, in.win)) return o.stage = kSSweepOut, o;
    if (uint64_t(r1.x1 - r1.x0) * uint64_t(r1.y1 - r1.y0) > quarter) return o.stage = kSBig, o;
    // 7. every texel of the swept rectangle: a surface between z_t and the box
    const TexRange t1 = RangeOf(r1, in.l0.f, in.far->levels);
    if (t1 == t0) return o.stage = kSHidden, o;
    const float n1 = MaxOver(near, t1);
    if (n1 > raw_of_w(zt)) {
      if (pass) return o.stage = kSNearR1, o;
      zocc = w_of_raw(n1);
      if (zocc < p.zmin) return o.stage = kSZmin, o;
      continue;
    }
    if (!(rt + kEps < MinOver(*in.far, t1))) return o.stage = kSFarR1, o;
    return o.stage = kSHidden, o;
  }
  return o.stage = kSNearR1, o;
}

struct Decision {
  bool hidden = false, plain = false, one_eye = false;
  Stage st[2] = {kSNearPlane, kSNearPlane};
};
inline Decision DecideBoth(const Vec3 corners[8], const EyeIn in[2], const Params& p) {
  Decision d;
  const bool sweep = !(p.flags & kFlagNoSweep);
  const SweepOut a = TestEyeSwept(corners, in[0], p, sweep), b = TestEyeSwept(corners, in[1], p, sweep);
  d.st[0] = a.stage, d.st[1] = b.stage;
  d.plain = a.plain && b.plain;
  d.hidden = a.stage == kSHidden && b.stage == kSHidden;
  d.one_eye = (a.stage == kSHidden && b.stage == kSOff) || (b.stage == kSHidden && a.stage == kSOff);
  return d;
}

// ---------------------------------------------------------------------------------------------------------------
// The per-thread culler: table, hysteresis, guards, oracle, counters.

enum Ref : uint32_t { kRefNoPyr = 0, kRefAge, kRefCut, kRefDmax, kRefLoad, kRefCs, kRefMulti, kRefCam, kRefCount };
inline const char* RefName(uint32_t r) {
  static const char* const k[kRefCount] = {"nopyr", "age", "cut", "dmax", "load", "cs", "multi", "cam"};
  return r < kRefCount ? k[r] : "?";
}

struct W {
  uint64_t cmds = 0, draws = 0, idx = 0;
  void Add(uint64_t d, uint64_t i) { ++cmds, draws += d, idx += i; }
};
struct Counters {
  uint64_t frames = 0, engaged = 0;
  uint64_t refused[kRefCount] = {};
  uint64_t full = 0, nocam = 0, skel = 0, pyr_frames = 0, pyr_eyes = 0;
  uint64_t lag_sum = 0, lag_max = 0;
  double dmove_sum = 0.0, dmove_max = 0.0;
  uint64_t dips_all = 0, idx_all = 0;  // phase 31 (executed DIPs + hidden commands' last weights)
  W cmds;                              // every phase-31 command
  W plain, sweep, would, one_eye;      // candidates (engaged frames): plain lagged test / swept / streak reached
  W hidden;                            // really not executed
  uint64_t trans_hide = 0, trans_unhide = 0, reload = 0;
  uint64_t stage[kStageCount] = {};    // left-eye stage of every tested command (diagnostic)
  uint64_t orc_n = 0, orc_dips = 0, orc_idx = 0;
  W o_true, o_false, o_missed;
  uint64_t max_run = 0, expo = 0;
  W false_size[3];  // < 32 px, 32..128, > 128 (largest side of the frame's own rectangle, left eye)
  uint64_t cpu_ns = 0, orc_ns = 0;
};

struct Guards {
  bool load = false, cutscene = false, multi = false;
};

struct Entry {
  uint64_t key = 0;  // 0 = empty slot
  Pose pose;
  Vec3 lo, hi;
  Vec3 corners[8];
  bool bad = false;          // no usable box: never hidden, not in the oracle
  bool hidden_now = false;   // hidden (not executed) the last time it came
  bool check_reload = false;
  uint8_t distrust = 0;      // oracle false hides: k_need = k << distrust (<= 64)
  uint32_t last_key = 0;     // the frame key it was last seen in
  uint32_t seen = 0, hide = 0;  // bit i: frame last_key - i (came / decided to hide)
  uint32_t epoch = 0;
  uint32_t streak = 0, false_run = 0;
  uint64_t pair = 0;         // the pyramid tag pair of the last counted hidden verdict
  uint32_t draws = 0, indices = 0;  // the last execution
};

struct Cmd {
  Entry* e = nullptr;
  bool plain = false, swept = false, would = false, one_eye = false, hide = false;
};

class Culler {
 public:
  Counters c;
  Culler() : table_(kTable), depth_(std::make_unique<CullDepth>()) {}

  // The first phase-31 command of a frame. poll(after_seq, CullDepth* out): the oldest published frame with a
  // larger sequence number (false: none).
  template <class Poll>
  void BeginFrame(uint32_t key, const CullCam& cam, const Params& p, const Guards& g, bool odd_half, Poll&& poll) {
    const auto t0 = std::chrono::steady_clock::now();
    const uint64_t orc0 = c.orc_ns;
    p_ = p, cur_ = key, odd_ = odd_half;
    ++c.frames;
    tot_[key % kTotRing] = Tot{key, 0, 0};
    CullCam cc = cam;
    cc.key = key;
    const CullCam& prev = cams_[(key - 1) % kCamRing];
    const auto rel = [](float a, float b) { return std::fabs(a - b) > kCutProj * std::max(std::fabs(a), std::fabs(b)); };
    const bool cut = !cc.ok || !(prev.ok && prev.key == key - 1) || Dist(cc.eye[0], prev.eye[0]) > kCutM ||
                     rel(cc.p00, prev.p00) || rel(cc.p11, prev.p11);
    cams_[key % kCamRing] = cc;
    if (cut) cut_key_ = key, ++epoch_;
    while (poll(last_seq_, depth_.get())) {
      last_seq_ = depth_->seq;
      OnDepth(*depth_);
    }
    if (key % 8 == 0) Compact();
    frame_ok_ = false;
    uint32_t why = kRefCount;
    if (g.load) why = kRefLoad;
    else if (g.cutscene) why = kRefCs;
    else if (g.multi) why = kRefMulti;
    else if (!cc.ok) why = kRefCam;
    for (int e = 0; e < 2 && why == kRefCount; ++e) {
      if (!have_[e]) {
        why = kRefNoPyr;
        break;
      }
      if (int32_t(ptag_[e] - cut_key_) < 0) {
        why = kRefCut;
        break;
      }
      if (key - ptag_[e] > p.age) {
        why = kRefAge;
        break;
      }
      const CullCam& pc = PyrCam(ptag_[e]);
      if (!(pc.ok && (HIZ_CULL_MUTANT == 4 || pc.key == ptag_[e]))) {
        why = kRefNoPyr;
        break;
      }
      if (Dist(cc.eye[e], pc.eye[e]) > p.dmax) {
        why = kRefDmax;
        break;
      }
    }
    if (why != kRefCount) {
      ++c.refused[why];
    } else {
      frame_ok_ = true;
      ++c.engaged;
      for (int e = 0; e < 2; ++e) {
        const CullCam& pc = PyrCam(ptag_[e]);
        EyeIn& in = ein_[e];
        in.far = &far_[e], in.near = &near_[e], in.l0 = l0_[e], in.sw = sw_[e], in.sh = sh_[e], in.win = win_[e];
        in.m = &pc.w2c[e], in.ra = pc.ra, in.rb = pc.rb;
        in.ec = cc.eye[HIZ_CULL_MUTANT == 2 ? 0 : e];
      }
      pair_ = (uint64_t(ptag_[0]) << 32) | ptag_[1];
      const uint64_t lag = key - std::min(ptag_[0], ptag_[1]);
      c.lag_sum += lag, c.lag_max = std::max(c.lag_max, lag);
      const double dm = Dist(cc.eye[0], cams_[ptag_[0] % kCamRing].eye[0]);
      c.dmove_sum += dm, c.dmove_max = std::max(c.dmove_max, dm);
    }
    const uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - t0).count());
    c.cpu_ns += ns - std::min<uint64_t>(ns, c.orc_ns - orc0);
  }

  // A phase-31 command. bound(Pose*, Vec3* lo, Vec3* hi) -> bool is called only when the command is new.
  template <class Bound>
  Cmd Command(uint64_t key, Bound&& bound) {
    Cmd r;
    if (!key) key = 1;
    Entry* e = Find(key);
    if (!e) {
      if (count_ >= kTableMaxLoad) {
        ++c.full;
        return r;
      }
      e = Insert(key);
      e->bad = !bound(&e->pose, &e->lo, &e->hi) || !Corners(e->pose, e->lo, e->hi, e->corners);
      e->last_key = cur_, e->epoch = epoch_;
    }
    r.e = e;
    const uint32_t d = cur_ - e->last_key;
    if (d) {
      e->seen = d >= 32 ? 0u : e->seen << d;
      e->hide = d >= 32 ? 0u : e->hide << d;
      e->last_key = cur_;
    }
    e->seen |= 1u;
    if (e->epoch != epoch_) e->streak = 0, e->pair = 0, e->epoch = epoch_;
    if (frame_ok_ && !e->bad) {
      const Decision dec = DecideBoth(e->corners, ein_, p_);
      ++c.stage[dec.st[0]];
      r.plain = dec.plain, r.swept = dec.hidden, r.one_eye = dec.one_eye;
      if (dec.hidden) {
        if (HIZ_CULL_MUTANT == 6 || e->pair != pair_) e->streak = std::min<uint32_t>(e->streak + 1, 1u << 30), e->pair = pair_;
      } else if (HIZ_CULL_MUTANT != 5) {
        e->streak = 0;
      }
      const uint32_t need = std::min<uint32_t>(kKMax, p_.k << std::min<uint32_t>(e->distrust, 6));
      r.would = dec.hidden && e->streak >= need;
    }
    if (r.would) e->hide |= 1u;
    r.hide = r.would && p_.mode >= 2 && (p_.mode != 3 || odd_);
    if (r.hide && !e->hidden_now) ++c.trans_hide;
    if (!r.hide && e->hidden_now) ++c.trans_unhide, e->check_reload = true;
    e->hidden_now = r.hide;
    return r;
  }

  // After the command: executed (with its DIPs) or hidden (its last weights stand in).
  void Finish(const Cmd& r, bool executed, uint32_t draws, uint32_t indices) {
    uint64_t d = draws, i = indices;
    if (r.e) {
      Entry& e = *r.e;
      if (executed) {
        if (e.check_reload && draws == 0 && e.draws > 0) ++c.reload;
        e.check_reload = false;
        e.draws = draws, e.indices = indices;
      } else {
        d = e.draws, i = e.indices;
        AddPh31(d, i);
      }
    }
    c.cmds.Add(d, i);
    if (r.plain) c.plain.Add(d, i);
    if (r.swept) c.sweep.Add(d, i);
    if (r.would) c.would.Add(d, i);
    if (r.one_eye) c.one_eye.Add(d, i);
    if (r.hide) c.hidden.Add(d, i);
  }

  // Every executed phase-31 DIP of the current frame (the DIP hook).
  void AddDip(uint32_t indices) { AddPh31(1, indices); }

  bool frame_ok() const { return frame_ok_; }
  uint32_t cur() const { return cur_; }
  size_t live() const { return count_; }
  const Params& params() const { return p_; }

 private:
  struct Tot {
    uint32_t key = 0;
    uint64_t dips = 0, idx = 0;
  };
  std::vector<Entry> table_, tmp_;
  size_t count_ = 0;
  std::unique_ptr<CullDepth> depth_;
  CullCam cams_[kCamRing];
  Tot tot_[kTotRing];
  Pyramid far_[2], near_[2];
  bool have_[2] = {false, false};
  uint32_t ptag_[2] = {0, 0};
  L0 l0_[2];
  uint32_t sw_[2] = {0, 0}, sh_[2] = {0, 0};
  Rect win_[2];
  EyeIn ein_[2];
  Params p_;
  uint32_t cur_ = 0, cut_key_ = 0, epoch_ = 1, last_seq_ = 0;
  uint64_t pair_ = 0;
  bool frame_ok_ = false, odd_ = false;

  static uint32_t Slot(uint64_t key) { return uint32_t((key * 0x9E3779B97F4A7C15ull) >> 52) & (kTable - 1); }
  Entry* Find(uint64_t key) {
    for (uint32_t i = Slot(key), n = 0; n < kTable; ++n, i = (i + 1) & (kTable - 1)) {
      if (table_[i].key == key) return &table_[i];
      if (!table_[i].key) return nullptr;
    }
    return nullptr;
  }
  Entry* Insert(uint64_t key) {
    uint32_t i = Slot(key);
    while (table_[i].key) i = (i + 1) & (kTable - 1);
    table_[i] = Entry{};
    table_[i].key = key;
    ++count_;
    return &table_[i];
  }
  void Compact() {
    tmp_.clear();
    for (const Entry& e : table_)
      if (e.key && cur_ - e.last_key <= kEvict) tmp_.push_back(e);
    if (tmp_.size() == count_) return;
    for (Entry& e : table_) e.key = 0;
    count_ = 0;
    for (const Entry& e : tmp_) *Insert(e.key) = e;
  }
  const CullCam& PyrCam(uint32_t tag) const {
#if HIZ_CULL_MUTANT == 4
    const CullCam& next = cams_[(tag + 1) % kCamRing];
    if (next.ok && next.key == tag + 1) return next;
#endif
    return cams_[tag % kCamRing];
  }
  void AddPh31(uint64_t d, uint64_t i) {
    Tot& t = tot_[cur_ % kTotRing];
    if (t.key == cur_) t.dips += d, t.idx += i;
    c.dips_all += d, c.idx_all += i;
  }

  void OnDepth(const CullDepth& d) {
    if (d.flags & kDepthSkeleton) {
      ++c.skel;
      return;
    }
    if (!(d.eyes & 3u) || !d.l0.w || !d.l0.h || d.l0.w > kMaxL0 || d.l0.h > kMaxL0) return;
    const CullCam& pc = cams_[d.tag % kCamRing];
    if (!(pc.ok && pc.key == d.tag)) {
      ++c.nocam;
      return;
    }
    for (int e = 0; e < 2; ++e) {
      if (!(d.eyes & (1u << e))) continue;
      far_[e].Build(d.far[e], d.l0.w, d.l0.h);
      BuildMax(near_[e], d.near[e], d.l0.w, d.l0.h);
      have_[e] = true, ptag_[e] = d.tag, l0_[e] = d.l0, sw_[e] = d.sw, sh_[e] = d.sh, win_[e] = d.win[e];
      ++c.pyr_eyes;
    }
    ++c.pyr_frames;
    if ((d.eyes & 3u) == 3u) Oracle(d.tag);
  }

  // The frame's own pyramid of both eyes arrived: every entry that came in frame f, the census test (no sweep, no
  // margin, kPadPx) against frame f's own camera.
  void Oracle(uint32_t f) {
    const auto t0 = std::chrono::steady_clock::now();
    const Tot& t = tot_[f % kTotRing];
    const CullCam& pc = cams_[f % kCamRing];
    if (t.key != f || !(pc.ok && pc.key == f)) return;
    ++c.orc_n, c.orc_dips += t.dips, c.orc_idx += t.idx;
    quest_hiz::Camera qc;
    qc.w2c[0] = pc.w2c[0], qc.w2c[1] = pc.w2c[1], qc.ok = true;
    quest_hiz::View v;
    v.cam = &qc, v.pyr = far_, v.l0 = l0_[0], v.sw = sw_[0], v.sh = sh_[0], v.win[0] = win_[0], v.win[1] = win_[1];
    for (Entry& e : table_) {
      if (!e.key || e.bad) continue;
      const uint32_t i = e.last_key - f;
      if (i >= 32 || !((e.seen >> i) & 1u)) continue;
      const bool dec = (e.hide >> i) & 1u;
      quest_hiz::Entry ce;
      ce.pose = e.pose, ce.lo = e.lo, ce.hi = e.hi;
      const bool truth = quest_hiz::TestEntry(ce, v, nullptr) == quest_hiz::kOccluded;
      if (dec && truth) {
        c.o_true.Add(e.draws, e.indices);
        e.false_run = 0;
      } else if (dec) {
        c.o_false.Add(e.draws, e.indices);
        ++e.false_run;
        c.max_run = std::max<uint64_t>(c.max_run, e.false_run);
        e.distrust = uint8_t(std::min<uint32_t>(e.distrust + 1u, 6u));
        uint32_t side = 0;
        for (int eye = 0; eye < 2; ++eye) {
          const quest_hiz::EyeProj pr = quest_hiz::Project(e.pose, e.lo, e.hi, pc.w2c[eye], v.sw, v.sh);
          if (pr.early != quest_hiz::kEyeVisible) continue;
          const Rect r = quest_hiz::Intersect(pr.px, v.win[eye]);
          if (r.Empty()) continue;
          if (!eye) side = uint32_t(std::max(pr.px.x1 - pr.px.x0, pr.px.y1 - pr.px.y0));
          const uint32_t fx = v.l0.f;
          for (uint32_t y = uint32_t(r.y0) / fx; y <= uint32_t(r.y1 - 1) / fx; ++y)
            for (uint32_t x = uint32_t(r.x0) / fx; x <= uint32_t(r.x1 - 1) / fx; ++x)
              c.expo += !(pr.near_raw + kEps < far_[eye].At(0, x, y));
        }
        c.false_size[side < 32 ? 0 : side <= 128 ? 1 : 2].Add(e.draws, e.indices);
      } else {
        if (truth) c.o_missed.Add(e.draws, e.indices);
        e.false_run = 0;
      }
    }
    c.orc_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - t0).count());
  }
};

inline std::string Pct(uint64_t a, uint64_t b) {
  char t[32];
  std::snprintf(t, sizeof(t), "%.2f", b ? 100.0 * double(a) / double(b) : 0.0);
  return t;
}

// "hiz-cull mode=1 ..." (one line per ~5 s window).
inline std::string Line(const Counters& c, const quest_hiz::RecStats& r, const Params& p, uint32_t trip_us) {
  const double per = c.frames ? 1.0 / double(c.frames) : 0.0;
  const double pe = c.engaged ? 1.0 / double(c.engaged) : 0.0;
  const double po = c.orc_n ? 1.0 / double(c.orc_n) : 0.0;
  std::string s;
  char b[640];
  std::snprintf(b, sizeof(b), "hiz-cull mode=%u k=%u pad=%.0f zmin_cm=%.0f bias_pm=%.0f age=%u dmax_cm=%.0f flags=%u "
                "frames=%llu engaged=%llu refused(",
                p.mode, p.k, p.pad, p.zmin * 100.0f, p.beta * 1000.0f, p.age, p.dmax * 100.0f, p.flags,
                (unsigned long long)c.frames, (unsigned long long)c.engaged);
  s += b;
  for (uint32_t i = 0; i < kRefCount; ++i) {
    std::snprintf(b, sizeof(b), "%s%s=%llu", i ? " " : "", RefName(i), (unsigned long long)c.refused[i]);
    s += b;
  }
  std::snprintf(b, sizeof(b),
                ") full=%llu nocam=%llu skel=%llu pyr=%llu eyes/pyr=%.2f lag=%.2f/%llu dmove_cm=%.0f/%.0f "
                "| ph31/f dips=%.1f idx=%.0fk cmds=%.1f",
                (unsigned long long)c.full, (unsigned long long)c.nocam, (unsigned long long)c.skel,
                (unsigned long long)c.pyr_frames, c.pyr_frames ? double(c.pyr_eyes) / double(c.pyr_frames) : 0.0,
                double(c.lag_sum) * pe, (unsigned long long)c.lag_max, c.dmove_sum * pe * 100.0, c.dmove_max * 100.0,
                double(c.dips_all) * per, double(c.idx_all) * per * 1e-3, double(c.cmds.cmds) * per);
  s += b;
  std::snprintf(b, sizeof(b), " | cand%%idx plain=%s sweep=%s streak=%s one_eye=%s",
                Pct(c.plain.idx, c.idx_all).c_str(), Pct(c.sweep.idx, c.idx_all).c_str(),
                Pct(c.would.idx, c.idx_all).c_str(), Pct(c.one_eye.idx, c.idx_all).c_str());
  s += b;
  std::snprintf(b, sizeof(b),
                " | hide/f cmds=%.1f draws=%.1f idx=%.1fk (%s%% idx, %s%% dips) trans/f hide=%.2f unhide=%.2f "
                "reload=%llu",
                double(c.hidden.cmds) * per, double(c.hidden.draws) * per, double(c.hidden.idx) * per * 1e-3,
                Pct(c.hidden.idx, c.idx_all).c_str(), Pct(c.hidden.draws, c.dips_all).c_str(),
                double(c.trans_hide) * per, double(c.trans_unhide) * per, (unsigned long long)c.reload);
  s += b;
  std::snprintf(b, sizeof(b),
                " | oracle n=%llu true=%s%% false=%s%% (cmds %.2f/f, max_run=%llu) missed=%s%% expo=%.1f/f "
                "false_share=%s%% false_by_size <32px=%s%% 32-128=%s%% >128=%s%%",
                (unsigned long long)c.orc_n, Pct(c.o_true.idx, c.orc_idx).c_str(),
                Pct(c.o_false.idx, c.orc_idx).c_str(), double(c.o_false.cmds) * po, (unsigned long long)c.max_run,
                Pct(c.o_missed.idx, c.orc_idx).c_str(), double(c.expo) * po,
                Pct(c.o_false.idx, c.o_true.idx + c.o_false.idx).c_str(),
                Pct(c.false_size[0].idx, c.orc_idx).c_str(), Pct(c.false_size[1].idx, c.orc_idx).c_str(),
                Pct(c.false_size[2].idx, c.orc_idx).c_str());
  s += b;
  std::snprintf(b, sizeof(b), " | cpu_ms/f=%.3f orc_ms/f=%.3f", double(c.cpu_ns) * per * 1e-6,
                double(c.orc_ns) * per * 1e-6);
  s += b;
  std::snprintf(b, sizeof(b),
                " | pass engaged=%llu published=%llu gpu_ms n=%llu min=%.3f med=%.3f max=%.3f trip_us=%u tripped=%d "
                "refused",
                (unsigned long long)r.engaged, (unsigned long long)r.published, (unsigned long long)r.gpu_n,
                r.gpu_n ? double(r.gpu_ns_min) * 1e-6 : 0.0, double(quest_hiz::GpuMedian(r)) * 1e-6,
                double(r.gpu_ns_max) * 1e-6, trip_us, r.tripped ? 1 : 0);
  s += b;
  for (uint32_t i = 0; i < quest_hiz::kRCount; ++i)
    if (r.refused[i]) s += std::string(" ") + quest_hiz::RefusalName(i) + "=" + std::to_string(r.refused[i]);
  static const char* const kStage[kStageCount] = {"hidden", "nearplane", "off",  "outside", "big",   "small",
                                                  "plain",  "zmin",      "ahead", "sweepout", "nearR1", "farR1"};
  s += " | stageL";
  for (uint32_t i = 0; i < kStageCount; ++i)
    if (c.stage[i]) s += std::string(" ") + kStage[i] + "=" + std::to_string(c.stage[i]);
  return s;
}

}  // namespace quest_hiz_cull
