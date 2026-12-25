// HIZ CENSUS: pure logic, std only. Included by the title hook (quest/hiz/hiz_title.inc inside
// gta4_native_hooks.cpp), the channel (quest/hiz/hiz_xr.inc), the renderer pass (quest/hiz/hiz_rec.inc: the level-0
// geometry and the sampling rule) and quest/hiz/tests/hiz_tests.cpp.
//
// Measurement only: what share of the G-buffer work under the static model command boundary (sub_821BB6D8) is
// hidden in BOTH eyes, tested after the fact against a conservative depth pyramid of the SAME frame's opaque depth
// (the X2 copy "822"), and what a two-phase culler (previous-frame pyramid + recovery) could keep of it. Nothing is
// skipped anywhere.
//
// Conventions: reversed-Z raw depth (1 near, 0 far / sky); a pyramid texel is the SMALLEST raw value (the farthest
// surface) of every source pixel it covers; a box is hidden in an eye when its nearest point (largest raw) is farther
// than the farthest surface of every texel its pixel rectangle touches. Everything uncertain counts as visible.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_set>
#include <vector>

#include "../sdc/sdc_vis.h"  // Mat4 (row-vector), Vec3, Pose, ToWorld: the command pose convention of the SDC census

namespace quest_hiz {

using quest_sdc_vis::Mat4;
using quest_sdc_vis::Pose;
using quest_sdc_vis::Vec3;

inline constexpr uint32_t kMaxL0 = 128;      // level-0 side bound per eye (texels)
inline constexpr uint32_t kMaxFactor = 32;   // footprint side bound (the shader's loop bound)
inline constexpr uint32_t kMinSource = 32;   // smaller sources are refused
inline constexpr uint32_t kBurst = 5;        // consecutive sampled frames at the start of each period
inline constexpr uint32_t kMinPeriod = 16;
inline constexpr uint32_t kLevels = 8;       // 128 .. 1
inline constexpr uint32_t kRing = 8;         // frames kept on the title side / in the channel
inline constexpr uint32_t kMaxLag = 8;       // a depth frame older than this is no longer waited for
inline constexpr float kEps = 1e-6f;         // raw margin: the box must be farther than the texel by this
inline constexpr float kMinW = 0.05f;        // clip w below this: the box touches the camera plane -> untested
inline constexpr float kPadPx = 1.0f;        // pixels added around the projected rectangle
// GPU work proxy (HISTORIC coefficients at 690 MHz, uncalibrated on the current pipeline): per eye 1.07 us binning
// floor + 0.64 us small-draw rebin per draw, ~2.5 ns per triangle (binning + VS). Printed as "proxy", never as a
// promised saving.
inline constexpr double kDrawUsPerEye = 1.71;
inline constexpr double kTriUsPerEye = 0.0025;

// The sampling rule shared by the renderer (tag = PresentCommand::submitted_frame) and the title (frame key).
inline uint32_t PeriodOf(uint32_t cvar) { return cvar ? std::max(cvar, kMinPeriod) : 0u; }
inline bool Sampled(uint32_t tag, uint32_t period) { return period && tag && tag % period < kBurst; }

struct L0 {
  uint32_t f = 0, w = 0, h = 0;
};
// The level-0 grid of an sw x sh source: one integer factor f for both axes, w x h <= kMaxL0^2.
inline bool L0Of(uint32_t sw, uint32_t sh, L0* out) {
  if (sw < kMinSource || sh < kMinSource || sw > kMaxL0 * kMaxFactor || sh > kMaxL0 * kMaxFactor) return false;
  const uint32_t f = std::max({1u, (sw + kMaxL0 - 1) / kMaxL0, (sh + kMaxL0 - 1) / kMaxL0});
  *out = L0{f, (sw + f - 1) / f, (sh + f - 1) / f};
  return true;
}

struct Rect {  // pixels, half-open [x0, x1) x [y0, y1), row 0 = top
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
};
inline Rect Intersect(const Rect& a, const Rect& b) {
  return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}
inline bool WindowOk(const Rect& r, uint32_t sw, uint32_t sh) {
  return !r.Empty() && r.x0 >= 0 && r.y0 >= 0 && r.x1 <= int32_t(sw) && r.y1 <= int32_t(sh);
}

// The level-0 texel (tx, ty) of a row-major sw x sh raw depth image: the host reference of hiz_l0.comp (the GPU
// computes exactly this). A texel whose footprint is not wholly inside `win` is 0 (unknown = far).
inline float L0Texel(const float* src, uint32_t sw, uint32_t sh, uint32_t f, const Rect& win, uint32_t tx,
                     uint32_t ty) {
  const int32_t x0 = int32_t(tx * f), y0 = int32_t(ty * f);
  const int32_t x1 = std::min(x0 + int32_t(f), int32_t(sw)), y1 = std::min(y0 + int32_t(f), int32_t(sh));
  if (!(x0 >= win.x0 && y0 >= win.y0 && x1 <= win.x1 && y1 <= win.y1)) return 0.0f;
  float m = 1.0f;
  for (int32_t y = y0; y < y1; ++y)
    for (int32_t x = x0; x < x1; ++x) {
      const float d = src[size_t(y) * sw + size_t(x)];
      m = d >= 0.0f ? std::min(m, d) : 0.0f;  // (NaN / negative: far)
    }
  return m;
}

// The CPU pyramid of one eye: level 0 as published, level L+1 = MIN of the (up to) 2x2 children, sizes rounded UP
// (a last odd column / row is its parent's only child in that axis), down to 1x1 or kLevels.
struct Pyramid {
  uint32_t levels = 0;
  uint32_t w[kLevels] = {}, h[kLevels] = {}, off[kLevels] = {};
  std::vector<float> data;
  void Build(const float* l0, uint32_t w0, uint32_t h0) {
    size_t total = 0;
    uint32_t cw = w0, ch = h0;
    levels = 0;
    for (; levels < kLevels; ++levels) {
      w[levels] = cw, h[levels] = ch, off[levels] = uint32_t(total);
      total += size_t(cw) * ch;
      if (cw == 1 && ch == 1) {
        ++levels;
        break;
      }
      cw = (cw + 1) / 2, ch = (ch + 1) / 2;
    }
    data.assign(total, 0.0f);
    std::copy(l0, l0 + size_t(w0) * h0, data.begin());
    for (uint32_t l = 1; l < levels; ++l) {
      const float* p = data.data() + off[l - 1];
      float* q = data.data() + off[l];
      const uint32_t pw = w[l - 1], ph = h[l - 1];
      for (uint32_t y = 0; y < h[l]; ++y)
        for (uint32_t x = 0; x < w[l]; ++x) {
          const uint32_t xa = 2 * x, ya = 2 * y, xb = std::min(xa + 1, pw - 1), yb = std::min(ya + 1, ph - 1);
          q[y * w[l] + x] = std::min(std::min(p[ya * pw + xa], p[ya * pw + xb]), std::min(p[yb * pw + xa], p[yb * pw + xb]));
        }
    }
  }
  float At(uint32_t l, uint32_t x, uint32_t y) const { return data[off[l] + y * w[l] + x]; }
};

// The frame camera, both eyes. view / proj: the guest's row-major 4x4 (grcViewport +0x180 / +0x1C0); the right eye
// as quest/stereo UpdateRightMatrix: clip' = clip - ipd * P[row 0], x and y only.
struct Camera {
  Mat4 w2c[2];
  bool ok = false;
};
inline Camera MakeCamera(const float view[16], const float proj[16], float ipd) {
  Camera c;
  for (int r = 0; r < 4; ++r)
    for (int col = 0; col < 4; ++col) {
      float s = 0.0f;
      for (int k = 0; k < 4; ++k) s += view[r * 4 + k] * proj[k * 4 + col];
      c.w2c[0].m[r][col] = s;
    }
  c.w2c[1] = c.w2c[0];
  c.w2c[1].m[3][0] -= ipd * proj[0];
  c.w2c[1].m[3][1] -= ipd * proj[1];
  c.ok = true;
  return c;
}

enum EyeV : uint8_t { kEyeVisible = 0, kEyeHidden, kEyeOff, kEyeNear, kEyeBad };

struct EyeProj {
  EyeV early = kEyeVisible;  // kEyeVisible = "test it"
  Rect px;                   // clamped to the image
  float near_raw = 0.0f;     // largest raw depth of the 8 corners
};
// The 8 corners of the model-space box [lo, hi] through the pose and the eye's world -> clip matrix.
inline EyeProj Project(const Pose& pose, Vec3 lo, Vec3 hi, const Mat4& m, uint32_t sw, uint32_t sh,
                       float pad = kPadPx) {
  EyeProj out;
  if (!(lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z) || !std::isfinite(lo.x + lo.y + lo.z + hi.x + hi.y + hi.z)) {
    out.early = kEyeBad;
    return out;
  }
  float nx0 = 1e30f, ny0 = 1e30f, nx1 = -1e30f, ny1 = -1e30f, zmax = -1e30f;
  for (int corner = 0; corner < 8; ++corner) {
    const Vec3 w = quest_sdc_vis::ToWorld(pose, {corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y,
                                                 corner & 4 ? hi.z : lo.z});
    const float cx = w.x * m.m[0][0] + w.y * m.m[1][0] + w.z * m.m[2][0] + m.m[3][0];
    const float cy = w.x * m.m[0][1] + w.y * m.m[1][1] + w.z * m.m[2][1] + m.m[3][1];
    const float cz = w.x * m.m[0][2] + w.y * m.m[1][2] + w.z * m.m[2][2] + m.m[3][2];
    const float cw = w.x * m.m[0][3] + w.y * m.m[1][3] + w.z * m.m[2][3] + m.m[3][3];
    if (!(cw > kMinW)) {  // (also NaN)
      out.early = kEyeNear;
      return out;
    }
    const float inv = 1.0f / cw;
    nx0 = std::min(nx0, cx * inv), nx1 = std::max(nx1, cx * inv);
    ny0 = std::min(ny0, cy * inv), ny1 = std::max(ny1, cy * inv);
    zmax = std::max(zmax, cz * inv);
  }
  const float fx0 = (nx0 * 0.5f + 0.5f) * float(sw) - pad, fx1 = (nx1 * 0.5f + 0.5f) * float(sw) + pad;
  const float fy0 = (0.5f - ny1 * 0.5f) * float(sh) - pad, fy1 = (0.5f - ny0 * 0.5f) * float(sh) + pad;
  if (!std::isfinite(fx0 + fx1 + fy0 + fy1 + zmax)) {
    out.early = kEyeBad;
    return out;
  }
  out.near_raw = zmax;
  const float lim = 1e6f;
  out.px = Intersect(Rect{int32_t(std::floor(std::max(fx0, -lim))), int32_t(std::floor(std::max(fy0, -lim))),
                          int32_t(std::ceil(std::min(fx1, lim))), int32_t(std::ceil(std::min(fy1, lim)))},
                     Rect{0, 0, int32_t(sw), int32_t(sh)});
  if (out.px.Empty()) out.early = kEyeOff;
  return out;
}

// One eye against its pyramid. `win`: the eye's displayed window (the whole image on whole-eye frames).
inline EyeV TestEye(const Pyramid& pyr, const L0& l0, const EyeProj& p, const Rect& win) {
  if (p.early != kEyeVisible) return p.early;
  const Rect r = Intersect(p.px, win);
  if (r.Empty()) return kEyeOff;
  if (!(p.near_raw >= 0.0f && p.near_raw <= 1.0f)) return kEyeBad;  // beyond the far / before the near plane
  const uint32_t f = l0.f;
  const uint32_t tx0 = uint32_t(r.x0) / f, tx1 = uint32_t(r.x1 - 1) / f;
  const uint32_t ty0 = uint32_t(r.y0) / f, ty1 = uint32_t(r.y1 - 1) / f;
  uint32_t l = 0;
  while (l + 1 < pyr.levels && ((tx1 >> l) - (tx0 >> l) >= 4 || (ty1 >> l) - (ty0 >> l) >= 4)) ++l;
  for (uint32_t y = ty0 >> l; y <= (ty1 >> l); ++y)
    for (uint32_t x = tx0 >> l; x <= (tx1 >> l); ++x)
      if (!(p.near_raw + kEps < pyr.At(l, x, y))) return kEyeVisible;
  return kEyeHidden;
}

enum Class : uint8_t { kVisible = 0, kOccluded, kOffBoth, kUntested, kClassCount };
inline Class Classify(EyeV l, EyeV r, bool* one_eye_hidden) {
  if (one_eye_hidden) *one_eye_hidden = false;
  if (l == kEyeNear || l == kEyeBad || r == kEyeNear || r == kEyeBad) return kUntested;
  if (l == kEyeOff && r == kEyeOff) return kOffBoth;
  const bool gone_l = l == kEyeHidden || l == kEyeOff, gone_r = r == kEyeHidden || r == kEyeOff;
  if (gone_l && gone_r) return kOccluded;
  if (one_eye_hidden) *one_eye_hidden = l == kEyeHidden || r == kEyeHidden;
  return kVisible;
}

// One published depth frame (both eyes' level 0). Written by the renderer, read by the title.
struct DepthFrame {
  uint32_t seq = 0;         // publication serial
  uint32_t tag = 0;         // PresentCommand::submitted_frame of the frame
  uint32_t sw = 0, sh = 0;  // the source (822) size
  L0 l0;
  uint32_t flags = 0;       // kDepthWindowed: the windows were applied (else whole eyes)
  Rect win[2];              // each eye's displayed window in source pixels (whole image when not windowed)
  uint32_t gpu_ns = 0;      // the pass' own timestamp pair
  float raw[2][kMaxL0 * kMaxL0] = {};
};
inline constexpr uint32_t kDepthWindowed = 1u;

// One static model command of a sampled frame.
struct Entry {
  uint64_t key = 0;  // quest_sdc::KeyOf (pose, model, flags + phase slot)
  Pose pose;
  Vec3 lo, hi;
  uint32_t draws = 0, indices = 0;  // the DIPs the guest issued under the command (title side, all of them)
  bool aabb = false;                // the drawable's own box (else the LOD models' sphere box)
  Vec3 slo, shi;                    // the LOD models' sphere box (used when aabb: the drawable box is unverified)
};

struct View {  // what a frame's test needs: camera + pyramids + grid + windows
  const Camera* cam = nullptr;
  const Pyramid* pyr = nullptr;  // [2]
  L0 l0;
  uint32_t sw = 0, sh = 0;
  Rect win[2];
};
inline Class TestEntry(const Entry& e, const View& v, bool* one_eye_hidden, float pad = kPadPx) {
  EyeV ev[2];
  for (int eye = 0; eye < 2; ++eye)
    ev[eye] = TestEye(v.pyr[eye], v.l0, Project(e.pose, e.lo, e.hi, v.cam->w2c[eye], v.sw, v.sh, pad), v.win[eye]);
  return Classify(ev[0], ev[1], one_eye_hidden);
}

struct Weight {
  uint64_t cmds = 0, draws = 0, indices = 0;
  void Add(const Entry& e) { ++cmds, draws += e.draws, indices += e.indices; }
  // both eyes draw every command: proxy us of GPU work
  double ProxyUs() const { return 2.0 * (double(draws) * kDrawUsPerEye + double(indices) / 3.0 * kTriUsPerEye); }
};
struct PairStats {
  uint64_t pairs = 0;
  Weight b_all;           // every command of N+k (the denominator of the phase-1 shares)
  Weight prev_occ;        // occluded in N (N's weights)
  Weight truth;           // occluded in N+k (own pyramid)
  Weight still;           // occluded in N+k and (same key) in N
  Weight p1, p1_true;     // phase 1: N+k's commands against N's pyramid / camera; of them truly occluded in N+k
  Weight p1_false;        // phase 1 hidden but visible in N+k (the recovery phase must draw them)
  Weight missed;          // occluded in N+k, not by phase 1
};
struct Counters {
  uint64_t sampled = 0, tested = 0, expired = 0;  // frames: recorded / tested / never got depth
  uint64_t lag_sum = 0, lag_max = 0;              // title frames between record and test
  Weight all;
  Weight cls[kClassCount];
  Weight one_eye;          // visible, but hidden in one eye
  uint64_t aabb = 0;       // commands with the drawable's own box
  Weight occ_sphere;       // occluded with the sphere box only (the drawable box at +32/+48 is not verified)
  uint64_t nodip = 0;      // commands without a DIP (culled inside by the game, or not loaded)
  uint64_t dips_all = 0, idx_all = 0;  // every DIP of phase 31 in tested frames (denominator)
  uint64_t cpu_ns = 0;     // title CPU of the census in sampled + tested frames
  PairStats k1, k4;
};

// The title-side ring of sampled frames.
struct FrameRec {
  uint32_t key = 0;
  bool open = false, tested = false;
  Camera cam;
  std::vector<Entry> e;
  std::vector<uint8_t> cls;
  Pyramid pyr[2];
  L0 l0;
  uint32_t sw = 0, sh = 0;
  Rect win[2];
  uint64_t dips_all = 0, idx_all = 0;
  View view() const {
    View v;
    v.cam = &cam, v.pyr = pyr, v.l0 = l0, v.sw = sw, v.sh = sh, v.win[0] = win[0], v.win[1] = win[1];
    return v;
  }
};

inline void Pair(const FrameRec& a, const FrameRec& b, PairStats& s) {
  ++s.pairs;
  std::unordered_set<uint64_t> occ_a;
  for (size_t i = 0; i < a.e.size(); ++i)
    if (a.cls[i] == kOccluded) occ_a.insert(a.e[i].key), s.prev_occ.Add(a.e[i]);
  const View va = a.view();
  for (size_t i = 0; i < b.e.size(); ++i) {
    const Entry& e = b.e[i];
    const bool truth = b.cls[i] == kOccluded;
    s.b_all.Add(e);
    if (truth) s.truth.Add(e);
    if (truth && occ_a.count(e.key)) s.still.Add(e);
    const bool p1 = TestEntry(e, va, nullptr) == kOccluded;
    if (p1) s.p1.Add(e);
    if (p1 && truth) s.p1_true.Add(e);
    if (p1 && !truth) s.p1_false.Add(e);
    if (!p1 && truth) s.missed.Add(e);
  }
}

class Census {
 public:
  Counters c;
  // A sampled frame's first command: its slot (an untested older frame in it expires).
  FrameRec* Begin(uint32_t key, const Camera& cam) {
    FrameRec& f = ring_[key % kRing];
    if (f.open && !f.tested && f.key != key) ++c.expired;
    f.key = key, f.open = true, f.tested = false, f.cam = cam;
    f.e.clear(), f.cls.clear();
    f.dips_all = f.idx_all = 0;
    ++c.sampled;
    return &f;
  }
  // Frames still waiting for depth (the caller polls the channel for each); expires the too old ones.
  template <class Fn>
  void ForPending(uint32_t key_now, Fn&& fn) {
    // oldest first, so a frame tested in the same poll as its k-predecessor still pairs with it
    FrameRec* pending[kRing];
    uint32_t n = 0;
    for (FrameRec& f : ring_) {
      if (!f.open || f.tested || f.key == key_now) continue;
      if (key_now - f.key > kMaxLag) {
        f.open = false, ++c.expired;
        continue;
      }
      pending[n++] = &f;
    }
    std::sort(pending, pending + n,
              [key_now](const FrameRec* a, const FrameRec* b) { return key_now - a->key > key_now - b->key; });
    for (uint32_t i = 0; i < n; ++i) fn(*pending[i]);
  }
  // The frame's own depth arrived: classify, accumulate, pair with the burst's earlier tested frames.
  void Test(FrameRec& f, const DepthFrame& d, uint32_t key_now) {
    f.l0 = d.l0, f.sw = d.sw, f.sh = d.sh, f.win[0] = d.win[0], f.win[1] = d.win[1];
    for (int eye = 0; eye < 2; ++eye) f.pyr[eye].Build(d.raw[eye], d.l0.w, d.l0.h);
    const View v = f.view();
    f.cls.resize(f.e.size());
    for (size_t i = 0; i < f.e.size(); ++i) {
      const Entry& e = f.e[i];
      bool one = false;
      const Class k = f.cam.ok ? TestEntry(e, v, &one) : kUntested;
      f.cls[i] = k;
      c.all.Add(e);
      c.cls[k].Add(e);
      if (one) c.one_eye.Add(e);
      if (e.aabb && k == kOccluded) {  // the sphere box contains the drawable box: occluded here => truly occluded
        Entry s = e;
        s.lo = e.slo, s.hi = e.shi;
        if (TestEntry(s, v, nullptr) == kOccluded) c.occ_sphere.Add(e);
      } else if (k == kOccluded) {
        c.occ_sphere.Add(e);
      }
      c.aabb += e.aabb;
      c.nodip += e.draws == 0;
    }
    c.dips_all += f.dips_all, c.idx_all += f.idx_all;
    f.tested = true;
    ++c.tested;
    const uint64_t lag = key_now - f.key;
    c.lag_sum += lag, c.lag_max = std::max(c.lag_max, lag);
    for (const uint32_t k : {1u, 4u}) {
      const FrameRec& a = ring_[(f.key - k) % kRing];
      if (a.open && a.tested && a.key == f.key - k) Pair(a, f, k == 1 ? c.k1 : c.k4);
    }
  }

 private:
  FrameRec ring_[kRing];
};

// The renderer's counters as the title reads them (HizRecStats).
inline constexpr uint32_t kGpuKeep = 64;  // pass times kept per 5 s window for the median (period >= 16: <= ~60)
struct RecStats {
  uint64_t engaged = 0, published = 0;
  uint64_t refused[16] = {};
  uint64_t gpu_ns_sum = 0, gpu_ns_max = 0, gpu_n = 0;
  uint64_t gpu_ns_min = 0;                      // (valid when gpu_n)
  uint32_t gpu_keep[kGpuKeep] = {};             // the window's first kGpuKeep pass times (ns, saturated)
  uint32_t trip_once_ms = 0, trip_slow_ms = 0;  // the trip limits in force
  bool tripped = false;
};
inline void AddGpu(RecStats& r, uint64_t ns) {
  if (r.gpu_n < kGpuKeep) r.gpu_keep[r.gpu_n] = uint32_t(std::min<uint64_t>(ns, UINT32_MAX));
  r.gpu_ns_min = r.gpu_n ? std::min(r.gpu_ns_min, ns) : ns;
  r.gpu_ns_sum += ns, ++r.gpu_n;
  r.gpu_ns_max = std::max(r.gpu_ns_max, ns);
}
// The median of the kept samples (the lower one for an even count; 0 without samples).
inline uint64_t GpuMedian(const RecStats& r) {
  const uint32_t n = uint32_t(std::min<uint64_t>(r.gpu_n, kGpuKeep));
  if (!n) return 0;
  uint32_t v[kGpuKeep];
  std::copy(r.gpu_keep, r.gpu_keep + n, v);
  std::nth_element(v, v + (n - 1) / 2, v + n);
  return v[(n - 1) / 2];
}

// GPU-hang safety of the pass (follow-up). The pass reads every 822 pixel of both eyes (~6 M fetches at 1680x1760)
// on 5 frames in a row; the first limits (4 ms once / 3 x 1.5 ms) would likely have latched it off in the first
// burst. It is a diagnostic on 5 of >= 16 frames: measure and log the cost, trip only on a clearly dangerous time -
// one sample above `once` or `run` samples in a row above `slow`. The trip stays latched for the launch.
inline constexpr uint32_t kTripOnceMs = 12, kTripSlowMs = 6, kTripRun = 3;
struct TripLimits {
  uint64_t once_ns = uint64_t(kTripOnceMs) * 1000000, slow_ns = uint64_t(kTripSlowMs) * 1000000;
  uint32_t run = kTripRun;
};
// The cvars in ms (0 or outside 1..1000 -> the default); slow is capped at once.
inline TripLimits TripOf(uint32_t once_ms, uint32_t slow_ms) {
  TripLimits l;
  if (once_ms >= 1 && once_ms <= 1000) l.once_ns = uint64_t(once_ms) * 1000000;
  if (slow_ms >= 1 && slow_ms <= 1000) l.slow_ns = uint64_t(slow_ms) * 1000000;
  l.slow_ns = std::min(l.slow_ns, l.once_ns);
  return l;
}
struct TripGuard {
  uint32_t slow = 0;
  bool tripped = false;
  // One measured pass; true exactly on the sample that trips.
  bool Step(uint64_t ns, const TripLimits& l) {
    slow = ns > l.slow_ns ? slow + 1 : 0;
    if (tripped || !(ns > l.once_ns || slow >= l.run)) return false;
    tripped = true;
    return true;
  }
};

// The eye windows of the FRAME, not of the last begun scope (the quest/nfg/n2.h fix, N2FrameRects): whole eyes
// when the frame renders whole eyes; else each eye's window fractions (normalized x0, y0, x1, y1 from
// quest_stereo::NdEyeClipInfo) rounded outward as stereo_tape EyeWindowRect (= quest_n2::N2WindowRect); a window
// that rounds to nothing in either eye -> whole eyes (the stereo layer then renders the scope whole). False: a
// windowed frame without fractions (the caller refuses the frame).
inline bool FrameWindows(bool whole, const float* left, const float* right, uint32_t sw, uint32_t sh, Rect win[2],
                         bool* windowed) {
  win[0] = win[1] = Rect{0, 0, int32_t(sw), int32_t(sh)};
  *windowed = false;
  if (whole) return true;
  if (!left || !right) return false;
  if (sw < 32 || sh < 32) return true;
  Rect r[2];
  for (int eye = 0; eye < 2; ++eye) {
    const float* f = eye ? right : left;
    const int32_t x0 = int32_t(std::floor(f[0] * float(sw))), y0 = int32_t(std::floor(f[1] * float(sh)));
    const int32_t x1 = std::min(int32_t(std::ceil(f[2] * float(sw))), int32_t(sw));
    const int32_t y1 = std::min(int32_t(std::ceil(f[3] * float(sh))), int32_t(sh));
    if (x1 <= x0 || y1 <= y0) return true;
    r[eye] = Rect{std::max(x0, 0), std::max(y0, 0), x1, y1};
  }
  win[0] = r[0], win[1] = r[1];
  *windowed = true;
  return true;
}

// A readback is published only for the recording that wrote it: the slot's frame-token generation at the record
// must equal the one at the fence (a rolled-back recording leaves the slot pending with a buffer it never wrote).
struct SlotGen {
  bool pending = false;
  uint64_t gen = 0;
};
enum class SlotVerdict : uint8_t { kNone = 0, kPublish, kStale };
inline SlotVerdict OnSlotFence(SlotGen& s, bool have_token, uint64_t gen) {
  if (!s.pending) return SlotVerdict::kNone;
  s.pending = false;
  return have_token && gen == s.gen ? SlotVerdict::kPublish : SlotVerdict::kStale;
}
// At the record: a pending slot of another generation is a rolled-back leftover (cleared, counted stale); a pending
// slot of the same generation is busy.
enum class SlotRecord : uint8_t { kFree = 0, kBusy, kStaleCleared };
inline SlotRecord OnSlotRecord(SlotGen& s, uint64_t gen) {
  if (!s.pending) return SlotRecord::kFree;
  if (s.gen == gen) return SlotRecord::kBusy;
  s.pending = false;
  return SlotRecord::kStaleCleared;
}

enum Refusal : uint32_t {
  kRNoScope = 0, kRNo822, kR822Check, kRNoTwin, kRSize, kRWindow, kRSlotBusy, kRTripped, kRInit,
  kRStale,    // a rolled-back recording's readback (dropped at the fence, or cleared at the next record)
  kRNoTs,     // the timestamp pair was not available at the fence (nothing published, no trip sample)
  kRAsync,    // debug.gta4.stereo_async 1: the right eye's replay could land inside the timestamp pair
  kRNoToken,  // no frame token for the recording slot
  kRCount
};
static_assert(kRCount <= 16, "RecStats::refused");
inline const char* RefusalName(uint32_t r) {
  static const char* const k[kRCount] = {"noscope", "no822", "822check", "notwin", "size",  "window", "slotbusy",
                                         "tripped", "init",  "stale",    "nots",   "async", "notoken"};
  return r < kRCount ? k[r] : "?";
}

inline std::string Pct(uint64_t a, uint64_t b) {
  char t[32];
  std::snprintf(t, sizeof(t), "%.2f%%", b ? 100.0 * double(a) / double(b) : 0.0);
  return t;
}

// "hiz-census period=30 sampled=.. tested=.. ..." (one line per 5 s window, the title thread)
inline std::string Line(const Counters& c, const RecStats& r, uint32_t period) {
  const double per = c.tested ? 1.0 / double(c.tested) : 0.0;
  std::string s;
  char b[512];
  std::snprintf(b, sizeof(b),
                "hiz-census period=%u sampled=%llu tested=%llu expired=%llu lag=%.1f/%llu cpu_ms/f=%.3f | rec "
                "engaged=%llu published=%llu gpu_ms n=%llu min=%.3f med=%.3f max=%.3f avg=%.3f trip=%u/%ux%u "
                "tripped=%d refused",
                period, (unsigned long long)c.sampled, (unsigned long long)c.tested, (unsigned long long)c.expired,
                c.tested ? double(c.lag_sum) / double(c.tested) : 0.0, (unsigned long long)c.lag_max,
                c.sampled ? double(c.cpu_ns) / double(c.sampled) * 1e-6 : 0.0, (unsigned long long)r.engaged,
                (unsigned long long)r.published, (unsigned long long)r.gpu_n,
                r.gpu_n ? double(r.gpu_ns_min) * 1e-6 : 0.0, double(GpuMedian(r)) * 1e-6, double(r.gpu_ns_max) * 1e-6,
                r.gpu_n ? double(r.gpu_ns_sum) / double(r.gpu_n) * 1e-6 : 0.0, r.trip_once_ms, r.trip_slow_ms,
                kTripRun, r.tripped ? 1 : 0);
  s += b;
  for (uint32_t i = 0; i < kRCount; ++i)
    if (r.refused[i]) s += std::string(" ") + RefusalName(i) + "=" + std::to_string(r.refused[i]);
  std::snprintf(b, sizeof(b),
                " | per tested frame: ph31 dips=%.1f idx=%.0f; cmds=%.1f draws=%.1f idx=%.0f aabb=%s nodip=%.1f",
                double(c.dips_all) * per, double(c.idx_all) * per, double(c.all.cmds) * per,
                double(c.all.draws) * per, double(c.all.indices) * per, Pct(c.aabb, c.all.cmds).c_str(),
                double(c.nodip) * per);
  s += b;
  static const char* const kName[kClassCount] = {"visible", "occluded", "off_both", "untested"};
  for (uint32_t k = 0; k < kClassCount; ++k) {
    const Weight& w = c.cls[k];
    std::snprintf(b, sizeof(b), " | %s cmds=%s draws=%s idx=%s (of ph31 idx %s) proxy_us/f=%.1f", kName[k],
                  Pct(w.cmds, c.all.cmds).c_str(), Pct(w.draws, c.all.draws).c_str(),
                  Pct(w.indices, c.all.indices).c_str(), Pct(w.indices, c.idx_all).c_str(), w.ProxyUs() * per);
    s += b;
  }
  std::snprintf(b, sizeof(b), " | one_eye idx=%s | occ_sphere idx=%s (of ph31 idx %s)",
                Pct(c.one_eye.indices, c.all.indices).c_str(), Pct(c.occ_sphere.indices, c.all.indices).c_str(),
                Pct(c.occ_sphere.indices, c.idx_all).c_str());
  s += b;
  for (const uint32_t k : {1u, 4u}) {
    const PairStats& p = k == 1 ? c.k1 : c.k4;
    std::snprintf(b, sizeof(b),
                  " | k%u pairs=%llu still=%s(of occ idx) p1=%s p1_true=%s p1_false=%s missed=%s (of cmd idx)", k,
                  (unsigned long long)p.pairs, Pct(p.still.indices, p.truth.indices).c_str(),
                  Pct(p.p1.indices, p.b_all.indices).c_str(), Pct(p.p1_true.indices, p.b_all.indices).c_str(),
                  Pct(p.p1_false.indices, p.b_all.indices).c_str(), Pct(p.missed.indices, p.b_all.indices).c_str());
    s += b;
  }
  return s;
}

}  // namespace quest_hiz
