// OCCL 1224: occlusion culling of the main G-buffer phase's model commands from the AppSW depth image. Pure logic, std
// only: included by the title (occl_title.inc), the channel (occl_shared.h), the recorder (occl_rec.inc) and the host
// tests (tests/occl_tests.cpp).
//
// The source: the R32F 2-layer image AppSW P2 writes every frame anyway (~4x4 eye pixels per texel, the FARTHEST of the
// 2x2 centre pixels; reversed-Z raw, 1 near .. 0 far / sky). occl_tiles.comp folds 6x6 texels into one tile per eye:
// farthest raw, nearest raw and four directional JUMPS (the largest silhouette step of raw going +x, -x, +y, -y).
//
// The test, in frame p's image (p = the newest published depth, 2-6 frames old), per eye, with the CURRENT eye E:
//  * (u, r) = (image position, raw) is a projective map of space, so the ray from E to a point P of the box is a straight
//    line u(r) = uP + m (r - rP), m = (uE wE - u wE) / (1 - wE / w) per 1/w in old homogeneous coordinates. A pure rotation has E = the old eye: m = 0, u(r) = uP, and
//    the plain lagged test is exact. Only translation moves u.
//  * the known solid is the visible surface; everything nearer than it is empty. The ray starts in the empty part and P
//    is behind the surface, so it crosses the surface - or it slips through a silhouette (a jump of r between two
//    neighbouring texels), behind which nothing is known. A ray going away from E moves by -m dr, so it can slip only
//    through a jump that RISES in that direction, and the strip it opens is |m| * jump texels wide.
//  * hidden in the eye = (1) every texel any of those rays passes (the box's rectangle and its positions at the nearest
//    surface there) was known and farther-than-the-box free, i.e. its farthest raw is above the box's nearest raw plus a
//    margin, and (2) |m| * jump <= eps texels in both axes. No streak: the verdict holds for this very frame.
//  * what the current eye window does not show needs no occluder: the swept rectangle is cut to the window's own swept
//    image, and a box wholly outside the window of an eye is hidden for that eye.
// Hidden = hidden in both eyes. Every unknown is visible: no depth, too old, moved too far, load, cutscene, outside the
// old window, a surface nearer than z_dyn (hands, body, weapon), a tile a moving vehicle / ped may cover.
//
// Mutants for the host tests: -DOCCL_MUTANT=n (list in tests/run_occl_tests.sh).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../hiz/hiz_cull.h"  // CullCam / MakeCullCam, Pose, Vec3, RecStats, TripGuard

#ifndef OCCL_MUTANT
#define OCCL_MUTANT 0
#endif

namespace quest_occl {

using quest_hiz::Pose;
using quest_hiz::Vec3;
using quest_hiz_cull::CullCam;

inline constexpr uint32_t kTile = 6;        // texels per tile side (occl_tiles.comp TILE)
inline constexpr uint32_t kMaxTiles = 96;   // tiles per side
inline constexpr uint32_t kMaxNodes = kMaxTiles * kMaxTiles;
inline constexpr uint32_t kMaxTexels = kTile * kMaxTiles;
inline constexpr float kMinW = 0.05f;
inline constexpr uint32_t kRing = 16;       // title cameras / records by frame key
inline constexpr uint32_t kModes = 2;       // 1 shadow, 2 hide
inline constexpr uint32_t kTruthEvery = 8;  // mode 1: every 8th frame's whole small depth comes back too

// ------------------------------------------------------------------------------------------------ the tile node --
// 8 x u16, every channel folded by MAX. Codes are the top 16 significant bits of the float (monotone for >= 0):
// CodeDown <= value <= CodeUp, 1.0 = 0xFE00, a relative step of 0.2 %.
enum Chan : uint32_t { kFarInv = 0, kNear, kJxp, kJxn, kJyp, kJyn, kUnknown, kPad, kChans };
struct Node {
  uint16_t v[8] = {};
};
static_assert(sizeof(Node) == 16);

inline uint32_t CodeDown(float r) { return r > 0.0f ? std::bit_cast<uint32_t>(std::min(r, 1.0f)) >> 14 : 0u; }
inline uint32_t CodeUp(float r) {
  if (!(r > 0.0f)) return 0u;
  return (std::bit_cast<uint32_t>(std::min(r, 1.0f)) + 0x3FFFu) >> 14;
}
inline float Decode(uint32_t code) { return std::bit_cast<float>(code << 14); }
inline Node UnknownNode() {
  Node n;
  n.v[kFarInv] = 0xFFFFu;
  n.v[kUnknown] = 1u;
  return n;
}

typedef uint16_t U16x8 __attribute__((vector_size(16)));
inline Node Max(const Node& a, const Node& b) {
  U16x8 x, y;
  std::memcpy(&x, &a, 16), std::memcpy(&y, &b, 16);
  const U16x8 z = x > y ? x : y;
  Node n;
  std::memcpy(&n, &z, 16);
  return n;
}

struct IRect {  // half-open
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
};
inline IRect Cut(const IRect& a, const IRect& b) {
  return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}
inline bool Inside(const IRect& r, const IRect& w) {
  return r.x0 >= w.x0 && r.y0 >= w.y0 && r.x1 <= w.x1 && r.y1 <= w.y1;
}
// Eye window fractions -> whole texels INSIDE it.
inline IRect WindowTexels(const float f[4], uint32_t w, uint32_t h) {
  return Cut({int32_t(std::ceil(f[0] * float(w) - 1e-4f)), int32_t(std::ceil(f[1] * float(h) - 1e-4f)),
              int32_t(std::floor(f[2] * float(w) + 1e-4f)), int32_t(std::floor(f[3] * float(h) + 1e-4f))},
             {0, 0, int32_t(w), int32_t(h)});
}

// The jump of the step b -> c in its direction (a, d = the texels before and after): a step that both neighbours repeat
// is a slanted plane (raw is linear in the image for a plane), not a silhouette. 1/8 of the step always counts.
inline float JumpOf(float before, float step, float after) {
  if (!(step > 0.0f)) return 0.0f;
  return std::max(step - std::max(0.0f, std::min(before, after)), step * 0.125f);
}

// The host reference of occl_tiles.comp: the tiles of one eye. tex: w x h raw depths; win: the texels that hold this
// frame's picture (others are stale and never read as depth).
inline void FoldTiles(const float* tex, uint32_t w, uint32_t h, const IRect& win, std::vector<Node>* out) {
  const uint32_t tw = (w + kTile - 1) / kTile, th = (h + kTile - 1) / kTile;
  out->assign(size_t(tw) * th, UnknownNode());
  const auto in = [&](int32_t x, int32_t y) { return x >= win.x0 && y >= win.y0 && x < win.x1 && y < win.y1; };
  const auto at = [&](int32_t x, int32_t y) {
    const float r = tex[size_t(y) * w + size_t(x)];
    return r >= 0.0f ? std::min(r, 1.0f) : 0.0f;  // (NaN / negative: far)
  };
  for (uint32_t ty = 0; ty < th; ++ty)
    for (uint32_t tx = 0; tx < tw; ++tx) {
      float lo = 1.0f, hi = 0.0f, j[4] = {};
      bool any = false;
      for (int32_t y = int32_t(ty * kTile); y < int32_t((ty + 1) * kTile); ++y)
        for (int32_t x = int32_t(tx * kTile); x < int32_t((tx + 1) * kTile); ++x) {
          if (!in(x, y)) continue;
          any = true;
          const float b = at(x, y);
          lo = std::min(lo, b), hi = std::max(hi, b);
          for (int axis = 0; axis < 2; ++axis) {
            const int32_t dx = axis ? 0 : 1, dy = axis ? 1 : 0;
            if (!in(x + dx, y + dy)) continue;
            const float c = at(x + dx, y + dy);
            const float d1 = c - b;
            const float d0 = in(x - dx, y - dy) ? b - at(x - dx, y - dy) : 0.0f;
            const float d2 = in(x + 2 * dx, y + 2 * dy) ? at(x + 2 * dx, y + 2 * dy) - c : 0.0f;
            j[axis * 2] = std::max(j[axis * 2], JumpOf(d0, d1, d2));
            j[axis * 2 + 1] = std::max(j[axis * 2 + 1], JumpOf(-d0, -d1, -d2));
          }
        }
      if (!any) continue;
      Node n;
#if OCCL_MUTANT == 1
      lo = hi;  // (the nearest surface taken for the farthest)
#endif
      n.v[kFarInv] = uint16_t(0xFFFFu - CodeDown(lo));
      n.v[kNear] = uint16_t(CodeUp(hi));
      for (int k = 0; k < 4; ++k) n.v[kJxp + k] = uint16_t(CodeUp(j[k]));
      (*out)[size_t(ty) * tw + tx] = n;
    }
}

// ------------------------------------------------------------------------------------------- the published frame --
struct TileFrame {
  uint32_t seq = 0, tag = 0;       // tag = the recorder's submitted frame = the title's frame key
  uint32_t w = 0, h = 0;           // the small image, texels
  uint32_t tw = 0, th = 0;
  IRect win[2];                    // texels that hold this frame's picture
  bool whole = false;              // whole eyes (the periodic whole frame)
  Node node[2][kMaxNodes];
};
struct TruthFrame {  // mode 1: the small image itself
  uint32_t seq = 0, tag = 0, w = 0, h = 0;
  IRect win[2];
  std::vector<float> raw[2];
};

// The channel's frames (occl_xr.inc, under its mutex): the recorder fills a free one, the title holds one.
class FramePool {
 public:
  TileFrame* Free() {
    if (!f_) f_ = std::make_unique<TileFrame[]>(3);
    for (int i = 0; i < 3; ++i)
      if (i != latest_ && i != held_) return &f_[i];
    return nullptr;  // (cannot happen: 3 frames, 2 roles)
  }
  void Publish(TileFrame* d) {
    d->seq = ++seq_;
    latest_ = int(d - f_.get());
  }
  const TileFrame* Take() {
    held_ = latest_;
    return held_ < 0 ? nullptr : &f_[held_];
  }

 private:
  std::unique_ptr<TileFrame[]> f_;
  int latest_ = -1, held_ = -1;
  uint32_t seq_ = 0;
};

// MAX pyramid over one eye's tiles.
struct Pyramid {
  uint32_t levels = 0, w[8] = {}, h[8] = {}, off[8] = {};
  std::vector<Node> n;
  void Shape(uint32_t tw, uint32_t th) {
    levels = 0;
    uint32_t total = 0;
    for (; levels < 8; ++levels) {
      w[levels] = tw, h[levels] = th, off[levels] = total;
      total += tw * th;
      if (tw <= 2 && th <= 2) {
        ++levels;
        break;
      }
      tw = (tw + 1) / 2, th = (th + 1) / 2;
    }
    if (n.size() < total) n.resize(total);
  }
  Node* L0() { return n.data(); }
  void Build() {
    for (uint32_t l = 1; l < levels; ++l) {
      const Node* a = n.data() + off[l - 1];
      Node* q = n.data() + off[l];
      const uint32_t pw = w[l - 1], ph = h[l - 1];
      for (uint32_t y = 0; y < h[l]; ++y) {
        const Node* r0 = a + size_t(2 * y) * pw;
        const Node* r1 = a + size_t(std::min(2 * y + 1, ph - 1)) * pw;
        for (uint32_t x = 0; x < w[l]; ++x) {
          const uint32_t xa = 2 * x, xb = std::min(xa + 1, pw - 1);
          *q++ = Max(Max(r0[xa], r0[xb]), Max(r1[xa], r1[xb]));
        }
      }
    }
  }
  // MAX over the tiles of texel rectangle r (inside the image) at the finest level with <= 48 nodes; stops at the first
  // row whose farthest raw is under the box (far_limit: the largest kFarInv that still hides).
  Node Query(const IRect& r, uint32_t far_limit) const {
    uint32_t x0 = uint32_t(r.x0) / kTile, y0 = uint32_t(r.y0) / kTile;
    uint32_t x1 = uint32_t(r.x1 - 1) / kTile, y1 = uint32_t(r.y1 - 1) / kTile, l = 0;
    while (l + 1 < levels && (x1 - x0 + 1) * (y1 - y0 + 1) > 48) x0 >>= 1, y0 >>= 1, x1 >>= 1, y1 >>= 1, ++l;
    Node m;
    for (uint32_t y = y0; y <= y1; ++y) {
      const Node* row = n.data() + off[l] + size_t(y) * w[l];
      for (uint32_t x = x0; x <= x1; ++x) m = Max(m, row[x]);
      if (m.v[kFarInv] > far_limit) return m;
    }
    return m;
  }
};

// ------------------------------------------------------------------------------------------------- the cameras --
// World (relative to `origin`) -> homogeneous texel coordinates: X = u w, Y = v w, w (u, v in texels, v down).
struct TexMat {
  float a[3][3] = {}, t[3] = {};
  void Point(Vec3 p, float o[3]) const {
    for (int c = 0; c < 3; ++c) o[c] = p.x * a[0][c] + p.y * a[1][c] + p.z * a[2][c] + t[c];
  }
  void Dir(Vec3 p, float o[3]) const {
    for (int c = 0; c < 3; ++c) o[c] = p.x * a[0][c] + p.y * a[1][c] + p.z * a[2][c];
  }
};
inline TexMat TexMatOf(const quest_hiz::Mat4& m, uint32_t w, uint32_t h, Vec3 origin) {
  TexMat o;
  double q[4][3];
  for (int r = 0; r < 4; ++r) {
    q[r][0] = (0.5 * double(m.m[r][0]) + 0.5 * double(m.m[r][3])) * double(w);
    q[r][1] = (0.5 * double(m.m[r][3]) - 0.5 * double(m.m[r][1])) * double(h);
    q[r][2] = double(m.m[r][3]);
  }
  for (int c = 0; c < 3; ++c) {
    for (int r = 0; r < 3; ++r) o.a[r][c] = float(q[r][c]);
    o.t[c] = float(double(origin.x) * q[0][c] + double(origin.y) * q[1][c] + double(origin.z) * q[2][c] + q[3][c]);
  }
  return o;
}
// b with row * a * b = row (a's inverse); false: singular.
inline bool Inverse(const float a[3][3], double b[3][3]) {
  double m[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) m[i][j] = double(a[i][j]);
  const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                     m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  if (!(std::fabs(det) > 1e-12)) return false;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      const int a1 = (j + 1) % 3, a2 = (j + 2) % 3, b1 = (i + 1) % 3, b2 = (i + 2) % 3;
      b[i][j] = (m[a1][b1] * m[a2][b2] - m[a1][b2] * m[a2][b1]) / det;
    }
  return true;
}
inline Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

// -------------------------------------------------------------------------------------------------- parameters --
enum Flag : uint32_t {
  kFlagNoWindow = 1,  // the current eye window is not used (boxes outside it stay visible)
  kFlagNoActors = 2,  // moving vehicles / peds are taken for static occluders (measurement only)
};
struct Params {
  uint32_t mode = 0;
  float eps = 0.25f;     // texels a silhouette may open (1 texel = ~4 eye pixels)
  float z_dyn = 0.8f;    // m: a tile with a nearer surface is unknown (hands, body, weapon)
  uint32_t age = 6;      // frames
  float dmax = 8.0f;     // m the eye may have moved since the depth frame
  float bias = 0.25f, beta = 0.02f;  // m, share: the box counts as this much nearer
  float edge = 4.0f;     // texels added around the current window
  uint32_t flags = 0;
};
inline Params ParamsOf(uint32_t mode, uint32_t eps_pct, uint32_t zdyn_cm, uint32_t age, uint32_t flags) {
  Params p;
  p.mode = std::min(mode, kModes);
  p.eps = eps_pct ? float(std::min(eps_pct, 800u)) * 0.01f : 0.25f;
  p.z_dyn = zdyn_cm ? float(std::min(zdyn_cm, 1000u)) * 0.01f : 0.8f;
  p.age = age ? std::min(age, 8u) : 6u;
  p.flags = flags;
  return p;
}
// (the timestamps hold a preemption by the system compositor: the device showed 1.06 ms once in 9 s for a 0.11 ms pass)
inline constexpr uint32_t kTripUs = 8000, kTripSlowUs = 1000, kTripRun = 8;
inline quest_hiz::TripLimits TripOf(uint32_t once_us) {  // one pass above it, or 8 in a row above 1 ms (above it if it is less)
  quest_hiz::TripLimits l;
  l.once_ns = uint64_t(once_us >= 100 && once_us <= 20000 ? once_us : kTripUs) * 1000;
  l.slow_ns = std::min<uint64_t>(l.once_ns, kTripSlowUs * 1000);
  l.run = kTripRun;
  return l;
}

// ------------------------------------------------------------------------------------------------- one frame's test --
enum Why : uint8_t {
  kHidden = 0,
  kOffWindow,  // (per eye) outside the current eye window
  kNearPlane,  // a corner at / behind the old or the current camera plane
  kOutside,    // needs a part of the old image that did not exist (turned / moved into view)
  kOpen,       // a surface at / behind the box, or sky
  kUnknownTile,// hands / a moving actor / no texel
  kAhead,      // the eye moved past half the occluder's distance
  kSweep,      // ever nearer surfaces along the rays
  kJump,       // a silhouette opens more than eps
  kBadBox,
  kWhyCount
};
inline const char* WhyName(uint32_t w) {
  static const char* const k[kWhyCount] = {"hidden", "offwin", "nearplane", "outside", "open",
                                           "unknown", "ahead", "sweep", "jump", "nobox"};
  return w < kWhyCount ? k[w] : "?";
}

struct EyeState {
  TexMat old, cur;
  float e[3] = {};        // the current eye in old homogeneous texel coordinates
  IRect old_win;
  float cur_win[4] = {};  // the current window (+ edge), current texels
  bool cur_win_on = false, ray_ok = false;
  float ray_u[4] = {}, ray_v[4] = {}, ray_su[4] = {}, ray_sv[4] = {};  // its corner rays: u at q = 0, slope per q = 1/w
};

struct Box {
  Vec3 c, x, y, z;  // world centre relative to the frame's origin, half axes
};
inline Box BoxOf(const Pose& p, Vec3 lo, Vec3 hi, Vec3 origin) {
  Box b;
  const Vec3 mid{0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), 0.5f * (lo.z + hi.z)};
  const Vec3 r = quest_sdc_vis::Rotate(p, mid);
  b.c = {p.pos.x - origin.x + r.x, p.pos.y - origin.y + r.y, p.pos.z - origin.z + r.z};
  b.x = quest_sdc_vis::Rotate(p, {0.5f * (hi.x - lo.x), 0, 0});
  b.y = quest_sdc_vis::Rotate(p, {0, 0.5f * (hi.y - lo.y), 0});
  b.z = quest_sdc_vis::Rotate(p, {0, 0, 0.5f * (hi.z - lo.z)});
  return b;
}
struct Corners8 {
  float x[8], y[8], w[8];
};
inline void Project(const TexMat& m, const Box& b, Corners8* o) {
  float c[3], ax[3], ay[3], az[3];
  m.Point(b.c, c), m.Dir(b.x, ax), m.Dir(b.y, ay), m.Dir(b.z, az);
  for (int i = 0; i < 8; ++i) {
    const float sx = i & 1 ? 1.0f : -1.0f, sy = i & 2 ? 1.0f : -1.0f, sz = i & 4 ? 1.0f : -1.0f;
    o->x[i] = c[0] + sx * ax[0] + sy * ay[0] + sz * az[0];
    o->y[i] = c[1] + sx * ax[1] + sy * ay[1] + sz * az[1];
    o->w[i] = c[2] + sx * ax[2] + sy * ay[2] + sz * az[2];
  }
}

struct Frame {
  bool ok = false;
  Params p;
  uint32_t w = 0, h = 0;
  float ra = 0, rb = 0;  // the depth frame's raw = ra + rb / w
  Vec3 origin;
  EyeState eye[2];
  Pyramid pyr[2];

  float RawOf(float ww) const { return ra + rb / ww; }

  // old / cur: the cameras of the depth frame and of this frame; cur_frac: this frame's eye windows (null: whole eyes).
  bool Setup(const Params& prm, const TileFrame& d, const CullCam& old_cam, const CullCam& cur_cam,
             const float (*cur_frac)[4]) {
    ok = false;
    p = prm;
    w = d.w, h = d.h;
    if (!old_cam.ok || !cur_cam.ok || !w || !h || d.tw > kMaxTiles || d.th > kMaxTiles) return false;
    ra = old_cam.ra, rb = old_cam.rb;
    origin = cur_cam.eye[0];
    for (int e = 0; e < 2; ++e) {
      EyeState& s = eye[e];
      s.old = TexMatOf(old_cam.w2c[e], w, h, origin);
      s.cur = TexMatOf(cur_cam.w2c[e], w, h, origin);
#if OCCL_MUTANT == 2
      s.old.Point(Sub(cur_cam.eye[0], origin), s.e);  // (the left eye's position for both eyes)
#else
      s.old.Point(Sub(cur_cam.eye[e], origin), s.e);
#endif
      s.old_win = d.win[e];
#if OCCL_MUTANT == 3
      s.old_win = {0, 0, int32_t(w), int32_t(h)};  // (the old window ignored)
#endif
      s.cur_win_on = s.ray_ok = false;
      if (cur_frac && !(p.flags & kFlagNoWindow)) {
        const float* f = cur_frac[e];
        s.cur_win[0] = f[0] * float(w) - p.edge, s.cur_win[1] = f[1] * float(h) - p.edge;
        s.cur_win[2] = f[2] * float(w) + p.edge, s.cur_win[3] = f[3] * float(h) + p.edge;
        s.cur_win_on = s.cur_win[2] > s.cur_win[0] && s.cur_win[3] > s.cur_win[1];
        double inv[3][3];
        if (s.cur_win_on && Inverse(s.cur.a, inv)) {
          s.ray_ok = true;
          for (int k = 0; k < 4; ++k) {
            const double u = s.cur_win[k & 1 ? 2 : 0], v = s.cur_win[k & 2 ? 3 : 1];
            double d3[3], o[3];
            for (int c = 0; c < 3; ++c) d3[c] = u * inv[0][c] + v * inv[1][c] + inv[2][c];
            for (int c = 0; c < 3; ++c) o[c] = d3[0] * s.old.a[0][c] + d3[1] * s.old.a[1][c] + d3[2] * s.old.a[2][c];
            if (!(o[2] > 0.1)) {  // (a ray that does not run into the old picture: no cut)
              s.ray_ok = false;
              break;
            }
            s.ray_u[k] = float(o[0] / o[2]), s.ray_v[k] = float(o[1] / o[2]);
            s.ray_su[k] = s.e[0] - s.ray_u[k] * s.e[2], s.ray_sv[k] = s.e[1] - s.ray_v[k] * s.e[2];
          }
        }
      }
      pyr[e].Shape(d.tw, d.th);
      std::copy(d.node[e], d.node[e] + size_t(d.tw) * d.th, pyr[e].L0());
      const uint32_t dyn = CodeDown(RawOf(std::max(p.z_dyn, 0.1f)));
      for (Node *n = pyr[e].L0(), *end = n + size_t(d.tw) * d.th; n != end; ++n)
        if (n->v[kNear] > dyn) *n = UnknownNode();
    }
    ok = true;
    return true;
  }

  // Tiles of the depth frame the (moving) box may have covered -> unknown. Before Finish(). Returns the tiles masked.
  uint32_t Mask(const Box& b) {
    uint32_t masked = 0;
    for (int e = 0; e < 2; ++e) {
      Corners8 k;
      Project(eye[e].old, b, &k);
      float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, wn = 1e30f, wf = -1e30f;
      bool cross = false;
      for (int i = 0; i < 8; ++i) {
        wn = std::min(wn, k.w[i]), wf = std::max(wf, k.w[i]);
        if (!(k.w[i] > kMinW)) {
          cross = true;
          continue;
        }
        const float q = 1.0f / k.w[i];
        x0 = std::min(x0, k.x[i] * q), x1 = std::max(x1, k.x[i] * q);
        y0 = std::min(y0, k.y[i] * q), y1 = std::max(y1, k.y[i] * q);
      }
      if (!(wf > kMinW)) continue;  // wholly behind the old camera
      if (cross) x0 = y0 = -1e6f, x1 = y1 = 1e6f, wn = kMinW;
      const auto lim = [](float v) { return int32_t(std::clamp(v, -1e6f, 1e6f)); };
      const IRect r = Cut({lim(std::floor(x0 - 1.5f)), lim(std::floor(y0 - 1.5f)), lim(std::ceil(x1 + 1.5f)),
                           lim(std::ceil(y1 + 1.5f))},
                          {0, 0, int32_t(w), int32_t(h)});
      if (r.Empty()) continue;
      const uint32_t near_code = CodeUp(RawOf(std::max(wn * 0.98f - 0.1f, kMinW))), far_code = CodeDown(RawOf(wf * 1.02f + 0.1f));
      Pyramid& y = pyr[e];
      for (uint32_t ty = uint32_t(r.y0) / kTile; ty <= uint32_t(r.y1 - 1) / kTile; ++ty)
        for (uint32_t tx = uint32_t(r.x0) / kTile; tx <= uint32_t(r.x1 - 1) / kTile; ++tx) {
          Node& n = y.L0()[size_t(ty) * y.w[0] + tx];
          if (n.v[kUnknown] || n.v[kNear] < far_code || 0xFFFFu - n.v[kFarInv] > near_code) continue;
          n = UnknownNode();
          ++masked;
        }
    }
    return masked;
  }
  void Finish() {
    for (int e = 0; e < 2; ++e) pyr[e].Build();
  }

  Why TestEye(int e, const Box& b) const {
    const EyeState& s = eye[e];
    Corners8 k;
    // 1. the current window
    if (s.cur_win_on) {
      Project(s.cur, b, &k);
      float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
      int behind = 0;
      for (int i = 0; i < 8; ++i) {
        if (!(k.w[i] > kMinW)) {
          ++behind;
          continue;
        }
        const float q = 1.0f / k.w[i];
        x0 = std::min(x0, k.x[i] * q), x1 = std::max(x1, k.x[i] * q);
        y0 = std::min(y0, k.y[i] * q), y1 = std::max(y1, k.y[i] * q);
      }
      if (!behind && (x1 < s.cur_win[0] || y1 < s.cur_win[1] || x0 > s.cur_win[2] || y0 > s.cur_win[3])) return kOffWindow;
    }
    // 2. the corners in the old picture
    Project(s.old, b, &k);
    float wn = 1e30f, u[8], v[8], q[8];
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < 8; ++i) {
      if (!(k.w[i] > kMinW) || !std::isfinite(k.x[i] + k.y[i])) return kNearPlane;
      wn = std::min(wn, k.w[i]);
      q[i] = 1.0f / k.w[i], u[i] = k.x[i] * q[i], v[i] = k.y[i] * q[i];
      x0 = std::min(x0, u[i]), x1 = std::max(x1, u[i]), y0 = std::min(y0, v[i]), y1 = std::max(y1, v[i]);
    }
    const float wb = (wn - p.bias) / (1.0f + p.beta);
    if (!(wb > kMinW)) return kNearPlane;
    const uint32_t far_limit = 0xFFFFu - CodeUp(RawOf(wb));
    // 3. the rectangle, then with the rays up to the nearest surface found in it (until that stops growing)
    float q_top = 1.0f / wb, rx0 = x0, ry0 = y0, rx1 = x1, ry1 = y1;
    uint32_t top = 0;
    Node m;
    for (int pass = 0;; ++pass) {
      float cx0 = rx0, cy0 = ry0, cx1 = rx1, cy1 = ry1;
      if (s.ray_ok) {  // cut to what the current window can show between the box and q_top
        float a0 = 1e30f, b0 = 1e30f, a1 = -1e30f, b1 = -1e30f;
        for (int i = 0; i < 4; ++i) {
          const float ut = s.ray_u[i] + s.ray_su[i] * q_top, vt = s.ray_v[i] + s.ray_sv[i] * q_top;
          a0 = std::min(a0, std::min(s.ray_u[i], ut)), a1 = std::max(a1, std::max(s.ray_u[i], ut));
          b0 = std::min(b0, std::min(s.ray_v[i], vt)), b1 = std::max(b1, std::max(s.ray_v[i], vt));
        }
        cx0 = std::max(cx0, a0), cx1 = std::min(cx1, a1), cy0 = std::max(cy0, b0), cy1 = std::min(cy1, b1);
        if (!(cx0 <= cx1 && cy0 <= cy1)) return kOutside;
      }
      if (!(std::fabs(cx0) < 1e6f && std::fabs(cx1) < 1e6f && std::fabs(cy0) < 1e6f && std::fabs(cy1) < 1e6f))
        return kOutside;
      const IRect r{int32_t(std::floor(cx0 - 1.0f)), int32_t(std::floor(cy0 - 1.0f)), int32_t(std::floor(cx1 + 1.0f)) + 1,
                    int32_t(std::floor(cy1 + 1.0f)) + 1};
      if (!Inside(r, s.old_win)) return kOutside;
      m = pyr[e].Query(r, far_limit);
      if (m.v[kFarInv] > far_limit) return m.v[kUnknown] ? kUnknownTile : kOpen;
      if (m.v[kNear] <= top) break;
      if (pass == 4) return kSweep;
      top = m.v[kNear];
#if OCCL_MUTANT == 4
      break;  // (no sweep: only the box's own rectangle)
#endif
      const float rt = Decode(top);
      const float wt = rt - ra > 0.0f ? rb / (rt - ra) : 1e30f;
      if (s.e[2] > 0.5f * wt) return kAhead;
      q_top = 1.0f / wt;
      rx0 = x0, ry0 = y0, rx1 = x1, ry1 = y1;
      for (int i = 0; i < 8; ++i) {
        const float den = 1.0f / (1.0f - q[i] * s.e[2]), dq = q_top - q[i];
        const float ut = u[i] + (s.e[0] - u[i] * s.e[2]) * den * dq, vt = v[i] + (s.e[1] - v[i] * s.e[2]) * den * dq;
        rx0 = std::min(rx0, ut), rx1 = std::max(rx1, ut), ry0 = std::min(ry0, vt), ry1 = std::max(ry1, vt);
      }
    }
    // 4. the silhouettes the rays may slip through (slope per raw = slope per q / rb)
#if OCCL_MUTANT != 5
    float mx0 = 0, mx1 = 0, my0 = 0, my1 = 0;
    for (int i = 0; i < 8; ++i) {
      const float den = 1.0f / (1.0f - q[i] * s.e[2]);
      const float mx = (s.e[0] - u[i] * s.e[2]) * den, my = (s.e[1] - v[i] * s.e[2]) * den;
      mx0 = std::min(mx0, mx), mx1 = std::max(mx1, mx), my0 = std::min(my0, my), my1 = std::max(my1, my);
    }
#if OCCL_MUTANT == 6
    std::swap(m.v[kJxp], m.v[kJxn]), std::swap(m.v[kJyp], m.v[kJyn]);  // (the wrong side of every silhouette)
#endif
    const float lim = p.eps * rb;
    if (-mx0 * Decode(m.v[kJxp]) > lim || mx1 * Decode(m.v[kJxn]) > lim || -my0 * Decode(m.v[kJyp]) > lim ||
        my1 * Decode(m.v[kJyn]) > lim)
      return kJump;
#endif
    return kHidden;
  }

  // The object's verdict; eyes[] = each eye's.
  bool Hidden(const Box& b, Why eyes[2]) const {
    eyes[0] = eyes[1] = kBadBox;
    if (!std::isfinite(b.c.x + b.c.y + b.c.z + b.x.x + b.x.y + b.x.z + b.y.x + b.y.y + b.y.z + b.z.x + b.z.y + b.z.z))
      return false;
    eyes[0] = TestEye(0, b);
    if (eyes[0] > kOffWindow) {
      eyes[1] = eyes[0];
      return false;
    }
#if OCCL_MUTANT == 7
    eyes[1] = eyes[0];  // (one eye decides)
    return true;
#endif
    eyes[1] = TestEye(1, b);
    return eyes[1] <= kOffWindow;
  }
};

// ----------------------------------------------------------------------------------------------- moving occluders --
struct Actor {
  uint32_t id = 0;
  bool always = false;   // peds, weapons: animated, moving even when their root stands
  float m[12] = {};      // rows right, forward, up, position
  float lo[3] = {}, hi[3] = {};
};
struct ActorSet {
  Vec3 cam;
  uint32_t n = 0;
  Actor a[24];
};
inline bool SamePose(const Actor& a, const Actor& b) {
  for (int i = 0; i < 9; ++i)
    if (!(std::fabs(a.m[i] - b.m[i]) < 0.003f)) return false;
  for (int i = 9; i < 12; ++i)
    if (!(std::fabs(a.m[i] - b.m[i]) < 0.01f)) return false;
  return true;
}
inline Box BoxOfActor(const Actor& a, Vec3 origin) {
  const float pad = 0.15f;
  float c[3], h[3];
  for (int i = 0; i < 3; ++i) c[i] = 0.5f * (a.lo[i] + a.hi[i]), h[i] = 0.5f * (a.hi[i] - a.lo[i]) + pad;
  Box b;
  b.c = {a.m[9] - origin.x + c[0] * a.m[0] + c[1] * a.m[3] + c[2] * a.m[6],
         a.m[10] - origin.y + c[0] * a.m[1] + c[1] * a.m[4] + c[2] * a.m[7],
         a.m[11] - origin.z + c[0] * a.m[2] + c[1] * a.m[5] + c[2] * a.m[8]};
  b.x = {h[0] * a.m[0], h[0] * a.m[1], h[0] * a.m[2]};
  b.y = {h[1] * a.m[3], h[1] * a.m[4], h[1] * a.m[5]};
  b.z = {h[2] * a.m[6], h[2] * a.m[7], h[2] * a.m[8]};
  return b;
}
// The last sets, oldest first (index 0 = oldest kept).
class ActorRing {
 public:
  static constexpr uint32_t kKeep = 12;
  void Push(const ActorSet& s) { ring_[seq_++ % kKeep] = s; }
  uint32_t size() const { return std::min(seq_, kKeep); }
  const ActorSet& At(uint32_t i) const { return ring_[(seq_ - size() + i) % kKeep]; }
  // Calls mask(actor pose) for every pose an actor that has moved since the frame seen from `cam` may have had in it.
  // Sets are matched by their camera position (standing still: several match, all are taken); none: every set.
  template <class F>
  uint32_t ForMoving(Vec3 cam, F&& mask) const {
    const uint32_t n = size();
    uint32_t first = n, last = 0, calls = 0;
    for (uint32_t i = 0; i < n; ++i)
      if (quest_hiz_cull::Dist(At(i).cam, cam) < 0.02f) first = std::min(first, i), last = i;
    if (first == n) {
      first = 0, last = n ? n - 1 : 0;
    } else {
      first = first ? first - 1 : 0, last = std::min(last + 1, n - 1);
    }
    for (uint32_t i = first; i < n && i <= last; ++i)
      for (uint32_t k = 0; k < At(i).n; ++k) {
        const Actor& a = At(i).a[k];
        bool dup = false;  // the same pose was already masked from the set before
        if (i > first)
          if (const Actor* p = Find(At(i - 1), a.id)) dup = SamePose(*p, a);
        if (dup) continue;
        bool moved = a.always;
        for (uint32_t j = i + 1; j < n && !moved; ++j) {
          const Actor* o = Find(At(j), a.id);
          moved = !o || !SamePose(*o, a);
        }
        if (moved) mask(a), ++calls;
      }
    return calls;
  }

 private:
  static const Actor* Find(const ActorSet& s, uint32_t id) {
    for (uint32_t i = 0; i < s.n; ++i)
      if (s.a[i].id == id) return &s.a[i];
    return nullptr;
  }
  ActorSet ring_[kKeep];
  uint32_t seq_ = 0;
};

// ------------------------------------------------------------------------------------------------ the shadow oracle --
struct Weight {
  uint64_t cmds = 0, draws = 0, indices = 0;
  void Add(uint32_t d, uint32_t i) { ++cmds, draws += d, indices += i; }
};
struct Rec {
  Box b;
  bool hidden = false;
  uint32_t draws = 0, indices = 0, model = 0;
};
struct Exposure {
  uint32_t texels = 0;   // picture texels whose surface lies inside the object's box (it, or something in its box)
  uint32_t open = 0;     // texels under its rectangle that show a surface behind the box's front
  bool bad = false;      // not testable (camera plane)
};
// The object against the picture of its OWN frame (its own camera: nothing is lagged): the ground truth at texel size.
inline Exposure TruthOf(const Box& b, const TexMat m[2], const TruthFrame& t, float ra, float rb) {
  Exposure o;
  for (int e = 0; e < 2; ++e) {
    Corners8 k;
    Project(m[e], b, &k);
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, wn = 1e30f, wf = 0.0f;
    for (int i = 0; i < 8; ++i) {
      if (!(k.w[i] > kMinW)) {
        o.bad = true;
        return o;
      }
      const float q = 1.0f / k.w[i];
      x0 = std::min(x0, k.x[i] * q), x1 = std::max(x1, k.x[i] * q);
      y0 = std::min(y0, k.y[i] * q), y1 = std::max(y1, k.y[i] * q);
      wn = std::min(wn, k.w[i]), wf = std::max(wf, k.w[i]);
    }
    const auto lim = [](float v) { return int32_t(std::clamp(v, -1e6f, 1e6f)); };
    const IRect r = Cut({lim(std::floor(x0)), lim(std::floor(y0)), lim(std::ceil(x1)), lim(std::ceil(y1))}, t.win[e]);
    if (r.Empty()) continue;
    const float r_near = ra + rb / wn;
    double inv[3][3];
    if (!Inverse(m[e].a, inv)) {
      o.bad = true;
      return o;
    }
    const auto len2 = [](Vec3 v) { return std::max(v.x * v.x + v.y * v.y + v.z * v.z, 1e-6f); };
    const float lx = len2(b.x), ly = len2(b.y), lz = len2(b.z);
    const auto lin = [](float d, float l2) {  // |d| / l2 <= 1, padded by 3 cm + 0.5 %
      const float l = std::sqrt(l2);
      return std::fabs(d) <= l * (l * 1.005f + 0.03f);
    };
    for (int32_t y = r.y0; y < r.y1; ++y)
      for (int32_t x = r.x0; x < r.x1; ++x) {
        const float raw = t.raw[e][size_t(y) * t.w + size_t(x)];
        if (raw > r_near) continue;
        ++o.open;
        const float ww = raw - ra > 0.0f ? rb / (raw - ra) : 1e30f;
        if (ww > wf * 1.01f + 0.05f) continue;
        const double h[3] = {(double(x) + 0.5) * ww - m[e].t[0], (double(y) + 0.5) * ww - m[e].t[1], ww - m[e].t[2]};
        Vec3 q;
        q.x = float(h[0] * inv[0][0] + h[1] * inv[1][0] + h[2] * inv[2][0]) - b.c.x;
        q.y = float(h[0] * inv[0][1] + h[1] * inv[1][1] + h[2] * inv[2][1]) - b.c.y;
        q.z = float(h[0] * inv[0][2] + h[1] * inv[1][2] + h[2] * inv[2][2]) - b.c.z;
        if (lin(q.x * b.x.x + q.y * b.x.y + q.z * b.x.z, lx) && lin(q.x * b.y.x + q.y * b.y.y + q.z * b.y.z, ly) &&
            lin(q.x * b.z.x + q.y * b.z.y + q.z * b.z.z, lz))
          ++o.texels;
      }
  }
  return o;
}

// ------------------------------------------------------------------------------------------------- the title side --
enum Refusal : uint32_t {
  kFNone = 0, kFNoDepth, kFAge, kFNoCam, kFBadCam, kFMoved, kFLoad, kFCutscene, kFMulti, kFProj, kFCount
};
inline const char* FrameRefusalName(uint32_t r) {
  static const char* const k[kFCount] = {"ok", "nodepth", "age", "nocam", "badcam", "moved", "load", "cutscene", "multi",
                                         "proj"};
  return r < kFCount ? k[r] : "?";
}
struct Guards {
  bool load = false, cutscene = false, multi = false;
};
struct Counters {
  uint64_t frames = 0, live = 0, refused[kFCount] = {};
  uint64_t lag_sum = 0, lag_max = 0;
  double moved_max = 0.0;
  uint64_t cpu_frames = 0, cpu_ns = 0, cpu_max = 0;  // timed frames: setup + decisions (without the oracle)
  uint64_t orc_ns = 0;
  Weight all, hid, hid_off;           // commands decided on live frames; hidden; of those outside both eye windows
  uint64_t why[kWhyCount] = {}, why_draws[kWhyCount] = {};  // the visible ones by the first failing eye
  uint64_t masks = 0, masked_tiles = 0;
  // mode 1
  uint64_t truth_frames = 0, truth_lost = 0, t_bad = 0;
  Weight t_all, t_true, t_false, t_big, t_missed;
  uint64_t t_texels = 0, t_worst = 0;
  uint32_t t_worst_model = 0;
};

class Occl {
 public:
  Counters c;
  // The first command of frame `key`. newest(): the newest published depth (null: none), which stays valid until the next
  // call of newest(). moving(cam, mask): ActorRing::ForMoving under the caller's lock. True: the caller times this
  // frame's decisions (every 8th frame: a clock read per command is not free) and reports them with AddCpu.
  template <class Newest, class Moving>
  bool BeginFrame(uint32_t key, const CullCam& cam, const Params& p, const Guards& g, const float (*frac)[4],
                  Newest&& newest, Moving&& moving) {
    const auto t0 = std::chrono::steady_clock::now();
    CloseFrame();
    ++c.frames;
    if (!frame_) frame_ = std::make_unique<Frame>();
    depth_ = newest();
    CamRec& r = cams_[key % kRing];
    r.key = key, r.cam = cam;
    p_ = p;
    key_ = key;
    live_ = false;
    const uint32_t why = Verdict(key, cam, p, g);
    ++c.refused[why];
    if (why == kFNone) {
      const CamRec& o = cams_[depth_->tag % kRing];
#if OCCL_MUTANT == 8
      const CullCam& oc = cams_[(depth_->tag + 1) % kRing].cam;  // (the camera of the frame after)
      if (!oc.ok) return false;
#else
      const CullCam& oc = o.cam;
#endif
      if (frame_->Setup(p, *depth_, oc, cam, frac)) {
#if OCCL_MUTANT != 9
        if (!(p.flags & kFlagNoActors))
          c.masks += moving(oc.eye[0], [&](const Actor& a) { c.masked_tiles += frame_->Mask(BoxOfActor(a, frame_->origin)); });
#endif
        frame_->Finish();
        live_ = true;
        ++c.live;
        const uint32_t lag = key - depth_->tag;
        c.lag_sum += lag, c.lag_max = std::max<uint64_t>(c.lag_max, lag);
      }
    }
    if (p.mode == 1 && live_ && key % kTruthEvery == 0) {
      RecFrame& f = recs_[key / kTruthEvery % kRecFrames];
      if (f.key) ++c.truth_lost;
      f.key = key, f.r.clear(), f.origin = frame_->origin, f.cam = cam;
      rec_ = &f;
    }
    frame_ns_ = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    return timed_ = live_ && key % 8 == 4;
  }
  bool live() const { return live_; }
  // A command's box. False: draw it.
  bool Decide(const Pose& pose, Vec3 lo, Vec3 hi) {
    last_ = Rec{};
    if (!live_) return false;
    // (wind / skinned vertices: 5 cm + 2 % of the size around the model's box)
    const Vec3 g{0.05f + 0.02f * (hi.x - lo.x), 0.05f + 0.02f * (hi.y - lo.y), 0.05f + 0.02f * (hi.z - lo.z)};
    last_.b = BoxOf(pose, {lo.x - g.x, lo.y - g.y, lo.z - g.z}, {hi.x + g.x, hi.y + g.y, hi.z + g.z}, frame_->origin);
    last_.hidden = frame_->Hidden(last_.b, eyes_);
    return last_.hidden;
  }
  void NoBox() {
    last_ = Rec{};
    eyes_[0] = eyes_[1] = kBadBox;
  }
  // After Decide / NoBox: the command's draws (its model's last known count when it was not run).
  void Finish(uint32_t model, uint32_t draws, uint32_t indices) {
    if (!live_) return;
    c.all.Add(draws, indices);
    if (last_.hidden) {
      c.hid.Add(draws, indices);
      if (eyes_[0] == kOffWindow && eyes_[1] == kOffWindow) c.hid_off.Add(draws, indices);
    } else {
      const Why w = eyes_[0] > kOffWindow ? eyes_[0] : eyes_[1];
      ++c.why[w], c.why_draws[w] += draws;
    }
    if (rec_ && eyes_[0] != kBadBox) {
      last_.model = model, last_.draws = draws, last_.indices = indices;
      rec_->r.push_back(last_);
    }
  }
  void AddCpu(uint64_t ns) { frame_ns_ += ns; }
  void CloseFrame() {
    if (timed_) ++c.cpu_frames, c.cpu_ns += frame_ns_, c.cpu_max = std::max(c.cpu_max, frame_ns_);
    timed_ = false;
    frame_ns_ = 0;
    rec_ = nullptr;
  }
  // Mode 1: the whole small depth of a sampled frame arrived.
  void Truth(const TruthFrame& t) {
    const auto t0 = std::chrono::steady_clock::now();
    RecFrame& f = recs_[t.tag / kTruthEvery % kRecFrames];
    if (!f.key || f.key != t.tag || t.tag == key_ || !f.cam.ok) return;
    const TexMat m[2] = {TexMatOf(f.cam.w2c[0], t.w, t.h, f.origin), TexMatOf(f.cam.w2c[1], t.w, t.h, f.origin)};
    ++c.truth_frames;
    for (const Rec& r : f.r) {
      const Exposure x = TruthOf(r.b, m, t, f.cam.ra, f.cam.rb);
      c.t_all.Add(r.draws, r.indices);
      if (x.bad) {
        ++c.t_bad;
      } else if (!r.hidden) {
        if (!x.open) c.t_missed.Add(r.draws, r.indices);
      } else if (!x.texels) {
        c.t_true.Add(r.draws, r.indices);
      } else {
        c.t_false.Add(r.draws, r.indices);
        if (x.texels >= 16) c.t_big.Add(r.draws, r.indices);
        c.t_texels += x.texels;
        if (x.texels > c.t_worst) c.t_worst = x.texels, c.t_worst_model = r.model;
      }
    }
    f.key = 0;
    c.orc_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
  }

 private:
  struct CamRec {
    uint32_t key = 0;
    CullCam cam;
  };
  static constexpr uint32_t kRecFrames = 4;
  struct RecFrame {
    uint32_t key = 0;
    Vec3 origin;
    CullCam cam;
    std::vector<Rec> r;
  };
  uint32_t Verdict(uint32_t key, const CullCam& cam, const Params& p, const Guards& g) {
    if (g.multi) return kFMulti;
    if (g.load) return kFLoad;
    if (g.cutscene) return kFCutscene;
    if (!cam.ok) return kFBadCam;
    if (!depth_ || !depth_->seq) return kFNoDepth;
    const TileFrame& d = *depth_;
    if (d.tag >= key || key - d.tag > p.age) return kFAge;
    const CamRec& o = cams_[d.tag % kRing];
    if (o.key != d.tag || !o.cam.ok) return kFNoCam;
    const double moved = quest_hiz_cull::Dist(o.cam.eye[0], cam.eye[0]);
    if (!(moved <= p.dmax)) return kFMoved;
    c.moved_max = std::max(c.moved_max, moved);
    // (a zoom keeps the geometry exact - each frame has its own matrices - but a scope / phone camera is not this view)
    if (std::fabs(o.cam.p00 - cam.p00) > 0.02f * std::fabs(cam.p00) || std::fabs(o.cam.p11 - cam.p11) > 0.02f * std::fabs(cam.p11))
      return kFProj;
    return kFNone;
  }
  Params p_;
  uint32_t key_ = 0;
  bool live_ = false, timed_ = false;
  const TileFrame* depth_ = nullptr;
  std::unique_ptr<Frame> frame_;
  CamRec cams_[kRing];
  Why eyes_[2] = {kBadBox, kBadBox};
  Rec last_;
  RecFrame recs_[kRecFrames];
  RecFrame* rec_ = nullptr;
  uint64_t frame_ns_ = 0;
};

// The recorder's counters (quest_xr::OcclRecStats).
enum RecRefusal : uint32_t {
  kRNoTarget = 0, kRNo822, kRMono, kRSize, kRWindow, kRSlotBusy, kRTripped, kRInit, kRStale, kRNoTs, kRAsync, kRNoToken,
  kRCount
};
static_assert(kRCount <= 16);
inline const char* RecRefusalName(uint32_t r) {
  static const char* const k[kRCount] = {"notarget", "no822", "mono", "size", "window", "slotbusy",
                                         "tripped", "init", "stale", "nots", "async", "notoken"};
  return r < kRCount ? k[r] : "?";
}

// The 5 s line.
inline std::string Line(const Counters& c, const quest_hiz::RecStats& r, const Params& p, uint32_t trip_us) {
  std::string s;
  char b[640];
  const double fr = c.live ? 1.0 / double(c.live) : 0.0;
  const auto ull = [](uint64_t v) { return (unsigned long long)v; };
  std::snprintf(b, sizeof(b),
                "occl mode=%u eps=%.2f frames=%llu live=%llu | per live frame: cmds=%.1f draws=%.1f idx=%.0f HIDDEN "
                "cmds=%.1f draws=%.1f (%.1f%%) idx=%.0f offwin=%.1f",
                p.mode, double(p.eps), ull(c.frames), ull(c.live), double(c.all.cmds) * fr, double(c.all.draws) * fr,
                double(c.all.indices) * fr, double(c.hid.cmds) * fr, double(c.hid.draws) * fr,
                c.all.draws ? 100.0 * double(c.hid.draws) / double(c.all.draws) : 0.0, double(c.hid.indices) * fr,
                double(c.hid_off.draws) * fr);
  s += b;
  std::snprintf(b, sizeof(b), " | cpu_us/f=%.0f max=%.0f gpu_us n=%llu med=%.0f max=%.0f trip=%u tripped=%d | age=%.1f/%llu "
                "moved_max=%.2fm masks/f=%.1f tiles/f=%.0f",
                c.cpu_frames ? double(c.cpu_ns) / double(c.cpu_frames) * 1e-3 : 0.0, double(c.cpu_max) * 1e-3, ull(r.gpu_n), double(quest_hiz::GpuMedian(r)) * 1e-3,
                double(r.gpu_ns_max) * 1e-3, trip_us, r.tripped ? 1 : 0, double(c.lag_sum) * fr, ull(c.lag_max),
                c.moved_max, double(c.masks) * fr, double(c.masked_tiles) * fr);
  s += b;
  s += " | shown draws/f by";
  for (uint32_t i = kNearPlane; i < kWhyCount; ++i)
    if (c.why[i]) {
      std::snprintf(b, sizeof(b), " %s=%.1f", WhyName(i), double(c.why_draws[i]) * fr);
      s += b;
    }
  s += " | frames off";
  for (uint32_t i = 1; i < kFCount; ++i)
    if (c.refused[i]) s += std::string(" ") + FrameRefusalName(i) + "=" + std::to_string(c.refused[i]);
  s += " | rec ok=" + std::to_string(r.engaged) + " published=" + std::to_string(r.published);
  for (uint32_t i = 0; i < kRCount; ++i)
    if (r.refused[i]) s += std::string(" ") + RecRefusalName(i) + "=" + std::to_string(r.refused[i]);
  if (p.mode == 1) {
    const double tf = c.truth_frames ? 1.0 / double(c.truth_frames) : 0.0;
    std::snprintf(b, sizeof(b),
                  " | ORACLE frames=%llu lost=%llu per frame: hidden true=%.1f FALSE=%.2f big=%.2f (texels avg %.1f worst "
                  "%llu model %u) missed cmds=%.1f draws=%.1f untestable=%.1f us/f=%.0f",
                  ull(c.truth_frames), ull(c.truth_lost), double(c.t_true.cmds) * tf, double(c.t_false.cmds) * tf,
                  double(c.t_big.cmds) * tf, c.t_false.cmds ? double(c.t_texels) / double(c.t_false.cmds) : 0.0,
                  ull(c.t_worst), c.t_worst_model, double(c.t_missed.cmds) * tf, double(c.t_missed.draws) * tf,
                  double(c.t_bad) * tf, double(c.orc_ns) * tf * 1e-3);
    s += b;
  }
  return s;
}

}  // namespace quest_occl
