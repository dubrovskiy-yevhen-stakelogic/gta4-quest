// SDC visibility census. Pure logic, std only: included by the title hook (gta4_native_hooks.cpp, SdcCommand) and
// by quest/sdc/tests/sdc_vis_tests.cpp.
//
// The question it answers before anything is built on it: what share of the static model commands of a frame is
// FULLY hidden behind what the previous frame drew? The test is the classic previous-frame depth pyramid one:
//   - the renderer publishes, per eye, a small image of the FARTHEST opaque depth per tile of a finished frame
//     (0 = near, 1 = far after normalisation; sky / nothing drawn = 1) with that frame's world -> clip matrices;
//   - a command's model-space box (the drawable's own bounds) goes through the command's pose and that old matrix;
//   - hidden = in BOTH eyes the whole box lies inside the old view, in front of the camera plane, and its NEAREST
//     depth is farther than the farthest depth of every tile its screen rectangle touches (plus a bias).
// Everything uncertain counts as visible: a box that crosses the camera plane or leaves the old view, a frame
// without a matching depth image, a degenerate bound. So the census is a LOWER bound of what is really hidden.
// Nothing is skipped by this file: it only decides and counts (the skip, if it is ever built, is a separate bit).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_sdc_vis {

inline constexpr int kTiles = 64;            // the published image is kTiles x kTiles per eye
inline constexpr int kLevels = 5;            // 64, 32, 16, 8, 4 (built on the CPU from level 0)
inline constexpr float kDepthBias = 2e-5f;   // the box must be farther than the tile by this much (0..1 depth)
inline constexpr float kRectPad = 1.5f;      // tiles added around the projected rectangle (raster / reprojection)
inline constexpr float kMinW = 0.05f;        // clip w below this: the box touches the camera plane -> visible
inline constexpr float kKeyMin = -1.0f;      // the nearest legal depth key (0 for plain 0..1 depth; the device feeds
                                             // -(raw reversed-Z) = -1 near .. 0 far, so one constant serves both)

struct Vec3 {
  float x = 0, y = 0, z = 0;
};

// Row-vector 4x4 (D3D / RAGE): clip = [x y z 1] * m, m[row][col], row 3 = translation.
struct Mat4 {
  float m[4][4] = {};
};

// One eye of a finished frame: farthest depth per tile (0 near .. 1 far) and its world -> clip matrix.
struct EyeDepth {
  std::array<float, kTiles * kTiles> far{};  // level 0, row 0 = top of the image (NDC y = +1)
  Mat4 world_to_clip;
};

// The pyramid of one eye: level L is (kTiles >> L)^2, each texel the max (farthest) of its 2x2 children.
struct Pyramid {
  std::array<float, kTiles * kTiles * 2> data{};
  std::array<int, kLevels> offset{};
  void Build(const float* far) {  // kTiles * kTiles values, row 0 = top
    int at = 0;
    offset[0] = 0;
    std::copy(far, far + kTiles * kTiles, data.begin());
    for (int level = 1; level < kLevels; ++level) {
      const int prev = kTiles >> (level - 1), size = kTiles >> level;
      const int src = offset[level - 1];
      at = src + prev * prev;
      offset[level] = at;
      for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
          const float* p = &data[src + (2 * y) * prev + 2 * x];
          data[at + y * size + x] = std::max(std::max(p[0], p[1]), std::max(p[prev], p[prev + 1]));
        }
    }
  }
  float At(int level, int x, int y) const { return data[offset[level] + y * (kTiles >> level) + x]; }
};

// A unit quaternion (x, y, z, w) and a position: the command's pose (the routine's sub_82860058 builds the same 3x4).
struct Pose {
  float qx = 0, qy = 0, qz = 0, qw = 1;
  Vec3 pos;
};

inline Vec3 Rotate(const Pose& p, Vec3 v) {
  // v' = v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v)
  const float cx = p.qy * v.z - p.qz * v.y + p.qw * v.x;
  const float cy = p.qz * v.x - p.qx * v.z + p.qw * v.y;
  const float cz = p.qx * v.y - p.qy * v.x + p.qw * v.z;
  return {v.x + 2.0f * (p.qy * cz - p.qz * cy), v.y + 2.0f * (p.qz * cx - p.qx * cz),
          v.z + 2.0f * (p.qx * cy - p.qy * cx)};
}

inline Vec3 ToWorld(const Pose& p, Vec3 v) {
  const Vec3 r = Rotate(p, v);
  return {r.x + p.pos.x, r.y + p.pos.y, r.z + p.pos.z};
}

enum class Verdict : uint8_t {
  kVisible = 0,    // some tile under the box is at least as far as the box
  kHidden,         // every tile under the box is nearer than the box, in this eye
  kNearPlane,      // the box touches the camera plane: not tested
  kOffView,        // the box is not wholly inside the old view: not tested
  kBadBound,       // empty / non-finite bound: not tested
  kCount
};

struct BoxOnScreen {
  Verdict early = Verdict::kVisible;  // kVisible here means "test it"
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // tile coordinates, inclusive float extents (already padded)
  float nearest = 0;                     // nearest depth of the box, 0..1
};

// Projects the 8 corners of the model-space box [lo, hi] through the pose and the eye's world -> clip matrix.
// pad: tiles added around the rectangle; clamp: a rectangle that leaves the old view is cut to it instead of being
// refused (the optimistic bracket only: what lies outside the old view is then simply not looked at).
inline BoxOnScreen ProjectBox(const Pose& pose, Vec3 lo, Vec3 hi, const Mat4& w2c, float pad = kRectPad,
                              bool clamp = false) {
  BoxOnScreen out;
  if (!(lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z) || !std::isfinite(lo.x + lo.y + lo.z + hi.x + hi.y + hi.z)) {
    out.early = Verdict::kBadBound;
    return out;
  }
  float nx0 = 2, ny0 = 2, nx1 = -2, ny1 = -2, nearest = 2;
  for (int corner = 0; corner < 8; ++corner) {
    const Vec3 w = ToWorld(pose, {corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y, corner & 4 ? hi.z : lo.z});
    const float cx = w.x * w2c.m[0][0] + w.y * w2c.m[1][0] + w.z * w2c.m[2][0] + w2c.m[3][0];
    const float cy = w.x * w2c.m[0][1] + w.y * w2c.m[1][1] + w.z * w2c.m[2][1] + w2c.m[3][1];
    const float cz = w.x * w2c.m[0][2] + w.y * w2c.m[1][2] + w.z * w2c.m[2][2] + w2c.m[3][2];
    const float cw = w.x * w2c.m[0][3] + w.y * w2c.m[1][3] + w.z * w2c.m[2][3] + w2c.m[3][3];
    if (!(cw > kMinW)) {  // (also catches NaN)
      out.early = Verdict::kNearPlane;
      return out;
    }
    const float inv = 1.0f / cw, x = cx * inv, y = cy * inv, z = cz * inv;
    nx0 = std::min(nx0, x), nx1 = std::max(nx1, x), ny0 = std::min(ny0, y), ny1 = std::max(ny1, y);
    nearest = std::min(nearest, z);
  }
  // NDC -> tile space: x -1..1 -> 0..kTiles, y +1..-1 -> 0..kTiles (row 0 = top)
  out.x0 = (nx0 * 0.5f + 0.5f) * kTiles - pad;
  out.x1 = (nx1 * 0.5f + 0.5f) * kTiles + pad;
  out.y0 = (0.5f - ny1 * 0.5f) * kTiles - pad;
  out.y1 = (0.5f - ny0 * 0.5f) * kTiles + pad;
  out.nearest = nearest;
  if (clamp && std::isfinite(out.x0 + out.x1 + out.y0 + out.y1) && nearest >= kKeyMin) {
    if (out.x1 <= 0.0f || out.y1 <= 0.0f || out.x0 >= float(kTiles) || out.y0 >= float(kTiles)) {
      out.early = Verdict::kOffView;  // wholly outside the old view: nothing to look at
      return out;
    }
    out.x0 = std::max(out.x0, 0.0f), out.y0 = std::max(out.y0, 0.0f);
    out.x1 = std::min(out.x1, float(kTiles)), out.y1 = std::min(out.y1, float(kTiles));
    if (!(out.x1 - out.x0 >= 1e-3f)) out.x1 = out.x0 + 1e-3f;
    if (!(out.y1 - out.y0 >= 1e-3f)) out.y1 = out.y0 + 1e-3f;
  }
  if (out.x0 < 0.0f || out.y0 < 0.0f || out.x1 > float(kTiles) || out.y1 > float(kTiles) || !(nearest >= kKeyMin) ||
      !std::isfinite(out.x0 + out.x1 + out.y0 + out.y1))
    out.early = Verdict::kOffView;  // any part outside what the old frame saw is unknown
  return out;
}

// The pyramid test of one eye: the level where the rectangle is at most 4 x 4 texels.
inline Verdict TestEye(const Pyramid& pyramid, const BoxOnScreen& box) {
  if (box.early != Verdict::kVisible) return box.early;
  int level = 0;
  const float extent = std::max(box.x1 - box.x0, box.y1 - box.y0);
  while (level + 1 < kLevels && extent > float(4 << level)) ++level;
  const int size = kTiles >> level;
  const int x0 = std::clamp(int(std::floor(box.x0)) >> level, 0, size - 1);
  const int x1 = std::clamp(int(std::ceil(box.x1) - 1) >> level, 0, size - 1);
  const int y0 = std::clamp(int(std::floor(box.y0)) >> level, 0, size - 1);
  const int y1 = std::clamp(int(std::ceil(box.y1) - 1) >> level, 0, size - 1);
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x)
      if (!(pyramid.At(level, x, y) + kDepthBias < box.nearest)) return Verdict::kVisible;
  return Verdict::kHidden;
}

// Both eyes: hidden only when hidden in both; otherwise the first non-hidden eye's verdict.
inline Verdict Test(const Pyramid eyes[2], const Mat4 w2c[2], const Pose& pose, Vec3 lo, Vec3 hi) {
  for (int eye = 0; eye < 2; ++eye) {
    const Verdict v = TestEye(eyes[eye], ProjectBox(pose, lo, hi, w2c[eye]));
    if (v != Verdict::kHidden) return v;
  }
  return Verdict::kHidden;
}

// The OPTIMISTIC bracket (never a skip rule: it can call a visible object hidden): the box shrunk to half its size
// about its centre (a bounding sphere's box is far larger than the model), no padding, the part of the rectangle
// inside the old view only. With Test (a lower bound) it brackets the true share of hidden commands.
inline Verdict TestOptimistic(const Pyramid eyes[2], const Mat4 w2c[2], const Pose& pose, Vec3 lo, Vec3 hi) {
  const Vec3 c = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
  const Vec3 h = {(hi.x - lo.x) * 0.25f, (hi.y - lo.y) * 0.25f, (hi.z - lo.z) * 0.25f};
  for (int eye = 0; eye < 2; ++eye) {
    const Verdict v = TestEye(
        eyes[eye], ProjectBox(pose, {c.x - h.x, c.y - h.y, c.z - h.z}, {c.x + h.x, c.y + h.y, c.z + h.z}, w2c[eye],
                              0.0f, true));
    if (v != Verdict::kHidden) return v;
  }
  return Verdict::kHidden;
}

// The REALISTIC estimate (what a shipped test could reach, still not a skip rule here): the model's own box when
// the caller has one, one tile of padding, and a rectangle that leaves the old view cut to it (the part outside
// the old view is taken as outside the current one too: true for a still camera, slightly optimistic in a turn).
inline Verdict TestTight(const Pyramid eyes[2], const Mat4 w2c[2], const Pose& pose, Vec3 lo, Vec3 hi) {
  for (int eye = 0; eye < 2; ++eye) {
    const Verdict v = TestEye(eyes[eye], ProjectBox(pose, lo, hi, w2c[eye], 1.0f, true));
    if (v != Verdict::kHidden) return v;
  }
  return Verdict::kHidden;
}

struct Counters {
  uint64_t frames = 0, frames_no_depth = 0;   // frames with commands / of them without a usable depth image
  uint64_t tested = 0, subs = 0;              // static commands of the main phase tested / title commands under them
  std::array<uint64_t, size_t(Verdict::kCount)> by{};       // commands per verdict
  std::array<uint64_t, size_t(Verdict::kCount)> subs_by{};  // title commands (draws) under them per verdict
  uint64_t opt_hidden = 0, opt_subs_hidden = 0;  // the optimistic bracket: commands / title commands under them
  uint64_t tight_hidden = 0, tight_subs_hidden = 0;  // the realistic estimate (TestTight)
  uint64_t aabb_ok = 0;                       // tested commands whose drawable box was usable (else the sphere box)
  uint64_t lag_sum = 0, lag_max = 0;          // age of the depth image in frames
  uint64_t test_ns = 0;                       // CPU ns spent in the tests (thread clock, sampled per frame)
};

// "sdc-vis frames=180 no_depth=0 lag=2.0/3 tested/f=412.3 hidden/f=141.0 (34.2%) draws/f=690.1 hidden_draws/f=188.0
//  (27.2%) visible/f=250.1 near/f=11.2 offview/f=9.0 bad/f=1.0 test_ms/f=0.210"
inline std::string Line(const Counters& c) {
  const double per = c.frames ? 1.0 / double(c.frames) : 0.0;
  const auto n = [&](Verdict v) { return double(c.by[size_t(v)]) * per; };
  const double hidden = double(c.by[size_t(Verdict::kHidden)]);
  const double hidden_subs = double(c.subs_by[size_t(Verdict::kHidden)]);
  const uint64_t with_depth = c.frames - c.frames_no_depth;
  char buf[800];
  std::snprintf(buf, sizeof(buf),
                "sdc-vis frames=%llu no_depth=%llu lag=%.1f/%llu tested/f=%.1f hidden/f=%.1f (%.1f%%) draws/f=%.1f "
                "hidden_draws/f=%.1f (%.1f%%) visible/f=%.1f near/f=%.1f offview/f=%.1f bad/f=%.1f test_ms/f=%.3f "
                "opt_hidden/f=%.1f (%.1f%%) opt_hidden_draws/f=%.1f (%.1f%%) tight_hidden/f=%.1f (%.1f%%) "
                "tight_hidden_draws/f=%.1f (%.1f%%) aabb_ok=%.1f%%",
                (unsigned long long)c.frames, (unsigned long long)c.frames_no_depth,
                with_depth ? double(c.lag_sum) / double(with_depth) : 0.0, (unsigned long long)c.lag_max,
                double(c.tested) * per, hidden * per, c.tested ? 100.0 * hidden / double(c.tested) : 0.0,
                double(c.subs) * per, hidden_subs * per, c.subs ? 100.0 * hidden_subs / double(c.subs) : 0.0,
                n(Verdict::kVisible), n(Verdict::kNearPlane), n(Verdict::kOffView), n(Verdict::kBadBound),
                double(c.test_ns) * per * 1e-6, double(c.opt_hidden) * per,
                c.tested ? 100.0 * double(c.opt_hidden) / double(c.tested) : 0.0, double(c.opt_subs_hidden) * per,
                c.subs ? 100.0 * double(c.opt_subs_hidden) / double(c.subs) : 0.0, double(c.tight_hidden) * per,
                c.tested ? 100.0 * double(c.tight_hidden) / double(c.tested) : 0.0,
                double(c.tight_subs_hidden) * per,
                c.subs ? 100.0 * double(c.tight_subs_hidden) / double(c.subs) : 0.0,
                c.tested ? 100.0 * double(c.aabb_ok) / double(c.tested) : 0.0);
  return buf;
}

}  // namespace quest_sdc_vis
