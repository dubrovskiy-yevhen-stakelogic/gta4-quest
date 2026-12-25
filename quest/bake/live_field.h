// LIVE FIELD (static lamps as in Vice City: the scene stays lit at a fraction of the cost of the dynamic ones): the
// static lamps' light as ONE field draw whose cost does not depend on the number of lamps, with the field built by the
// game itself from the lamps it emits - no files, no capture tour, the whole city. Std only (bake_renderer.cpp, the
// host test quest/bake/tests/live_field_test.cpp).
//
// Why (Quest 3S, night docks, 690 MHz): a title pair of a lamp whose support holds the camera costs ~0.28 ms GPU (a
// full-screen draw), an area pair ~0.07; the same lamp in the tile pass B costs MORE (~0.6 ms per full-eye lamp: B's
// per-lamp registers are fetched per pixel) - every per-lamp scheme is dear on this GPU. The files' field
// (bake_city.h) is cheaper with a trivial shader; its real shader (two levels of page tables, 8 nodes of two lobes
// each) keeps half of that, and its data exists for the docks only.
//
// What:
//   - LiveStreamer::Note() - every ps6 pair of the D plan with readable registers, every frame (recorder thread): a
//     lamp table by the content key (bake_manifest.h LampKey: type, position 1/64 m, radius, the cone). A lamp seen
//     `stable` frames with one key whose colour and intensity did not change by 10 % for `settle` frames is static (a
//     moving lamp changes its key every frame and never gets there; a flickering lamp and every lamp during the
//     clock's ramp stay the title's - as they are drawn today). A lamp leaves when it stood well inside the view for
//     `miss` frames in a row without being emitted (the game switched it off: dawn, a broken lamp - no ghost light),
//     when it was not seen for `keep` frames, or when it is farther than `far_m` from the camera. A lamp behind the
//     player stays (the game does not emit what it culls): turning round finds it in the field at once.
//   - a worker builds the image of the static lamps around the camera into the idle one of the two host-visible
//     buffers (CityStreamer's protocol: a buffer is rewritten only kCityRetireFrames frames after its last use): two
//     camera-centred cascades of kLiveN nodes each (h0 = 2 m: +-95 m, +-31 m up / down; h1 = 8 m: +-380 m, +-124 m),
//     origins snapped to 4 cells (a rebuild keeps every node where it was). A lamp is IN the field only when its whole
//     support ball lies inside the coarse cascade - else it stays the title's / B's (never half in the field).
//   - a node: C = sum of the lamps' colF at the node (nd_light.glsl ndPs6: spot x 1.1111 x sat(att^4 - 0.1) x rgb x w)
//     and v = sum(lum(colF) Ln) / sum(lum(colF)) - the mean direction, |v| <= 1 the share of the light that comes from
//     one side. The draw (live_field.frag): E(N) = C (|v| sat(N. v^) + (1 - |v|) kLiveAmb) - one lamp: exactly ps6's
//     diffuse; lamps from all sides: an ambient.
//   - the snapshot is a CitySnap (bake_city.h) with `live.on`: n5.inc's matching (lamp_w), the frame gain (the clock's
//     lamp ramp) and bake_draw.inc's buffer / set / pipeline code are the files' path unchanged; only the module
//     (live_field.frag) and the block (PackLiveBlock) differ.
// The image (uvec4 per node, x fastest; cascade 0 first): .x = C of the node (RGB9E5), .y = v (snorm8 x | y << 8 |
// z << 16), .zw = the same two words of the node at x + 1 (the last x: itself) - a trilinear sample is 4 loads.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "bake_city.h"
#include "bake_manifest.h"

namespace quest_bake {

inline constexpr uint32_t kLiveNx = 96, kLiveNy = 96, kLiveNz = 32;
inline constexpr uint32_t kLiveNodes = kLiveNx * kLiveNy * kLiveNz;      // 294912 per cascade
inline constexpr uint32_t kLiveNodeWords = 4;                            // one uvec4
inline constexpr uint32_t kLiveWords = 2u * kLiveNodes * kLiveNodeWords;  // 2359296 words = 9 MiB
inline constexpr float kLiveAmb = 0.25f;  // the ambient share's weight (live_field.frag has the same constant)

struct LiveLamp {
  uint64_t key = 0;
  float pos[3] = {0, 0, 0}, dir[3] = {0, 0, 0}, rgb[3] = {0, 0, 0};
  float inv_r2 = 0, r = 0, cone_c0 = 0, cone_k = 0, w = 0;
  uint32_t first = 0, last = 0, seen = 0;
  uint32_t changed = 0;                    // the frame of the last intensity / colour change (first sighting: first)
  uint32_t miss = 0;                       // frames in a row it stood well inside the view and was not emitted
  float ref[4] = {0, 0, 0, 0};             // rgb, w at that change
};
// The lamp of a ps6 contribution's c208..c219 (vs[k] = c[208 + k]; bk_manifest.py: pos vs[1], dir vs[2], inv_r2
// vs[5].x, cone vs[9].x / vs[10].x, rgbw vs[11]). false: a register is not finite, no support, or no light.
inline bool LiveLampOf(const float vs[12][4], LiveLamp& o) {
  for (int k = 0; k < 12; ++k)
    for (int i = 0; i < 4; ++i)
      if (!std::isfinite(vs[k][i])) return false;
  const double r = Radius(vs, 3);
  if (!(r > 0.0)) return false;
  o.key = LampKey(vs, 3);
  for (int i = 0; i < 3; ++i) {
    o.pos[i] = vs[1][i];
    o.dir[i] = vs[2][i];
    o.rgb[i] = vs[11][i];
  }
  o.inv_r2 = vs[5][0];
  o.r = float(r);
  o.cone_c0 = vs[9][0];
  o.cone_k = vs[10][0];
  o.w = vs[11][3];
  return true;
}
// colF of the lamp at P with the intensity w (ndPs6; bk_field.py lamp_colf) and Ln (unit, P -> lamp). false: no light.
inline bool LiveColF(const LiveLamp& l, float w, const float P[3], float col[3], float Ln[3]) {
  const float lx = l.pos[0] - P[0], ly = l.pos[1] - P[1], lz = l.pos[2] - P[2];
  const float d2 = lx * lx + ly * ly + lz * lz;
  const float a0 = 1.0f - d2 * l.inv_r2;
  if (!(a0 > 0.0f)) return false;
  const float a2 = a0 * a0;
  const float attf = std::fmin(a2 * a2 - 0.1f, 1.0f);
  if (!(attf > 0.0f)) return false;
  const float inv = 1.0f / std::sqrt(std::fmax(d2, 1e-12f));
  Ln[0] = lx * inv;
  Ln[1] = ly * inv;
  Ln[2] = lz * inv;
  const float sd = -(Ln[0] * l.dir[0] + Ln[1] * l.dir[1] + Ln[2] * l.dir[2]) - l.cone_c0;
  const float spot = std::fmin(std::fmax(l.cone_k * sd, 0.0f), 1.0f);
  const float k = spot * 1.1111111f * attf * w;
  if (!(k > 0.0f)) return false;
  col[0] = k * l.rgb[0];
  col[1] = k * l.rgb[1];
  col[2] = k * l.rgb[2];
  return true;
}

struct LiveCascade {
  float origin[3] = {0, 0, 0};  // node (0, 0, 0)
  float h = 0.0f;
};
// The cascades around a camera: node 0 at the camera minus half the extent, snapped down to 4 cells.
inline void LiveCascadesAt(const float cam[3], float h0, float h1, LiveCascade c[2]) {
  const uint32_t n[3] = {kLiveNx, kLiveNy, kLiveNz};
  for (int l = 0; l < 2; ++l) {
    c[l].h = l ? h1 : h0;
    const float snap = 4.0f * c[l].h;
    for (int i = 0; i < 3; ++i)
      c[l].origin[i] = std::floor((cam[i] - 0.5f * float(n[i] - 1) * c[l].h) / snap) * snap;
  }
}
// The lamp's whole support inside the cascade's box (one cell in: the last cell's far nodes hold its zero).
inline bool LiveInside(const LiveLamp& l, const LiveCascade& c) {
  const uint32_t n[3] = {kLiveNx, kLiveNy, kLiveNz};
  for (int i = 0; i < 3; ++i) {
    const float lo = c.origin[i] + c.h, hi = c.origin[i] + float(n[i] - 2) * c.h;
    if (l.pos[i] - l.r < lo || l.pos[i] + l.r > hi) return false;
  }
  return true;
}
inline uint32_t LiveSnorm8(float v) {
  const float q = std::floor(std::fmin(std::fmax(v, -1.0f), 1.0f) * 127.0f + 0.5f);
  return uint32_t(int32_t(q)) & 0xFFu;
}
inline float LiveUnSnorm8(uint32_t u) { return std::fmax(float(int32_t(u << 24) >> 24) / 127.0f, -1.0f); }

// The image of `lamps` (each with its own w) for the cascades `c` into dst (kLiveWords words). `acc` is the caller's
// scratch (7 floats per node). Returns the number of nodes with light (both cascades).
inline uint32_t LiveBuildImage(const std::vector<LiveLamp>& lamps, const LiveCascade c[2], uint32_t* dst,
                               std::vector<float>& acc) {
  const uint32_t n[3] = {kLiveNx, kLiveNy, kLiveNz};
  acc.resize(size_t(kLiveNodes) * 7u);
  uint32_t lit = 0;
  for (int l = 0; l < 2; ++l) {
    std::fill(acc.begin(), acc.end(), 0.0f);
    const float h = c[l].h, ih = 1.0f / h;
    for (const LiveLamp& L : lamps) {
      int32_t lo[3], hi[3];
      bool any = true;
      for (int i = 0; i < 3; ++i) {
        lo[i] = std::max<int32_t>(0, int32_t(std::ceil((L.pos[i] - L.r - c[l].origin[i]) * ih)));
        hi[i] = std::min<int32_t>(int32_t(n[i]) - 1, int32_t(std::floor((L.pos[i] + L.r - c[l].origin[i]) * ih)));
        any = any && lo[i] <= hi[i];
      }
      if (!any) continue;
      for (int32_t z = lo[2]; z <= hi[2]; ++z) {
        for (int32_t y = lo[1]; y <= hi[1]; ++y) {
          float* a = acc.data() + (size_t(z) * n[1] + size_t(y)) * n[0] * 7u + size_t(lo[0]) * 7u;
          float P[3] = {0.0f, c[l].origin[1] + float(y) * h, c[l].origin[2] + float(z) * h};
          for (int32_t x = lo[0]; x <= hi[0]; ++x, a += 7) {
            P[0] = c[l].origin[0] + float(x) * h;
            float col[3], Ln[3];
            if (!LiveColF(L, L.w, P, col, Ln)) continue;
            const float lum = 0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2];
            a[0] += col[0];
            a[1] += col[1];
            a[2] += col[2];
            a[3] += lum * Ln[0];
            a[4] += lum * Ln[1];
            a[5] += lum * Ln[2];
            a[6] += lum;
          }
        }
      }
    }
    uint32_t* out = dst + size_t(l) * kLiveNodes * kLiveNodeWords;
    const float* a = acc.data();
    for (uint32_t i = 0; i < kLiveNodes; ++i, a += 7) {
      uint32_t w0 = 0, w1 = 0;
      if (a[6] > 0.0f) {
        const float cc[3] = {a[0], a[1], a[2]};
        w0 = Rgb9e5(cc);
        const float is = 1.0f / a[6];
        w1 = LiveSnorm8(a[3] * is) | LiveSnorm8(a[4] * is) << 8 | LiveSnorm8(a[5] * is) << 16;
        if (w0) ++lit;
      }
      out[size_t(i) * 4u] = w0;
      out[size_t(i) * 4u + 1u] = w1;
    }
    // .zw = the node at x + 1 (the last x of a row: itself)
    for (uint32_t i = 0; i < kLiveNodes; ++i) {
      const uint32_t j = (i % kLiveNx) + 1u < kLiveNx ? i + 1u : i;
      out[size_t(i) * 4u + 2u] = out[size_t(j) * 4u];
      out[size_t(i) * 4u + 3u] = out[size_t(j) * 4u + 1u];
    }
  }
  return lit;
}

// The host twin of live_field.frag's sample: C and v at P (trilinear inside a cascade; the fine cascade within its
// box, blended into the coarse one over its last 4 cells). false: outside the coarse cascade.
inline bool LiveSampleCascade(const uint32_t* words, const LiveCascade& c, int l, const float P[3], float C[3], float v[3],
                              float* edge_cells) {
  const uint32_t n[3] = {kLiveNx, kLiveNy, kLiveNz};
  float f[3], t[3];
  uint32_t i0[3];
  float edge = 1e9f;
  for (int i = 0; i < 3; ++i) {
    f[i] = (P[i] - c.origin[i]) / c.h;
    if (!(f[i] >= 0.0f) || !(f[i] <= float(n[i] - 1))) return false;
    edge = std::fmin(edge, std::fmin(f[i], float(n[i] - 1) - f[i]));
    i0[i] = uint32_t(std::fmin(std::floor(f[i]), float(n[i] - 2)));
    t[i] = f[i] - float(i0[i]);
  }
  if (edge_cells) *edge_cells = edge;
  const uint32_t* base = words + size_t(l) * kLiveNodes * kLiveNodeWords;
  for (int i = 0; i < 3; ++i) C[i] = v[i] = 0.0f;
  for (uint32_t k = 0; k < 8; ++k) {
    const uint32_t dx = k & 1u, dy = (k >> 1) & 1u, dz = k >> 2;
    const float w = (dx ? t[0] : 1 - t[0]) * (dy ? t[1] : 1 - t[1]) * (dz ? t[2] : 1 - t[2]);
    const size_t node = (size_t(i0[2] + dz) * n[1] + (i0[1] + dy)) * n[0] + i0[0];
    const uint32_t* q = base + node * 4u + (dx ? 2u : 0u);
    float a[3];
    Un9e5(q[0], a);
    C[0] += w * a[0];
    C[1] += w * a[1];
    C[2] += w * a[2];
    v[0] += w * LiveUnSnorm8(q[1]);
    v[1] += w * LiveUnSnorm8(q[1] >> 8);
    v[2] += w * LiveUnSnorm8(q[1] >> 16);
  }
  return true;
}
inline constexpr float kLiveBlendCells = 4.0f;
inline bool LiveSample(const uint32_t* words, const LiveCascade c[2], const float P[3], float C[3], float v[3]) {
  float e0 = 0.0f, C0[3], v0[3];
  const bool in0 = LiveSampleCascade(words, c[0], 0, P, C0, v0, &e0);
  const float k0 = in0 ? std::fmin(e0 / kLiveBlendCells, 1.0f) : 0.0f;
  if (k0 >= 1.0f) {
    for (int i = 0; i < 3; ++i) C[i] = C0[i], v[i] = v0[i];
    return true;
  }
  float C1[3], v1[3];
  if (!LiveSampleCascade(words, c[1], 1, P, C1, v1, nullptr)) {
    if (!in0) return false;
    for (int i = 0; i < 3; ++i) C[i] = C0[i] * k0, v[i] = v0[i];
    return true;
  }
  for (int i = 0; i < 3; ++i) {
    C[i] = in0 ? C0[i] * k0 + C1[i] * (1.0f - k0) : C1[i];
    v[i] = in0 ? v0[i] * k0 + v1[i] * (1.0f - k0) : v1[i];
  }
  return true;
}
// E(P, n) of the field: C (|v| sat(n . v^) + (1 - |v|) kLiveAmb)
inline void LiveShade(const float C[3], const float v[3], const float n[3], float E[3]) {
  const float len = std::fmin(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), 1.0f);
  const float nd = len > 1e-6f ? std::fmin(std::fmax((n[0] * v[0] + n[1] * v[1] + n[2] * v[2]) / len, 0.0f), 1.0f) : 0.0f;
  const float k = len * nd + (1.0f - len) * kLiveAmb;
  for (int i = 0; i < 3; ++i) E[i] = C[i] * k;
}

// ---- the uniform block of the live draw (set 2 binding 0, std140 uvec4 q[16]; live_field.frag) -----------------------
//   q[0..3]  the analytic ray map            q[4..7]  PS c12, c15, c208, c209 (the list header's first 4 vec4)
//   q[8]     cascade 0 origin xyz, 1 / h      q[9]     cascade 1 origin xyz, 1 / h
//   q[12]    0, 0, flags (bit 0 the specular term), 0        q[13]    gain (float), 0, 0, 0
inline void PackLiveBlock(const CitySnap& s, const float ray[16], const uint32_t ps_words[16], float gain, uint32_t flags,
                          uint32_t out[kBakeBlockWords]) {
  std::memset(out, 0, kBakeBlockWords * 4u);
  std::memcpy(out, ray, 64);
  std::memcpy(out + 16, ps_words, 64);
  for (int l = 0; l < 2; ++l) {
    const float h[4] = {s.live.origin[l][0], s.live.origin[l][1], s.live.origin[l][2], 1.0f / s.live.h[l]};
    std::memcpy(out + 32 + 4 * l, h, 16);
  }
  out[50] = flags;
  std::memcpy(out + 52, &gain, 4);
}

// ---- the streamer (CityStreamer's twin for the live source) ---------------------------------------------------------
class LiveStreamer {
 public:
  struct Config {
    float h0 = 2.0f, h1 = 8.0f;
    float move_m = 16.0f;     // a rebuild when the camera is this far from the image's camera
    uint32_t stable = 6;      // frames with one key before a lamp is static
    uint32_t settle = 108;    // frames without a colour / intensity change before it is static (3 s at 36)
    uint32_t keep = 21600;    // frames without a sighting before a lamp leaves (10 min at 36)
    uint32_t miss = 36;       // frames in view without being emitted before it leaves (1 s at 36)
    float far_m = 700.0f;     // a lamp farther than this from the camera leaves (it cannot be in the image)
    float reach_m = 420.0f;   // the static set's signature counts the lamps within this of the camera (max norm)
    uint32_t min_gap = 10;    // frames between two jobs
    uint32_t max_lamps = 2048;
  };
  ~LiveStreamer() { Stop(); }
  void Configure(const Config& c) {
    std::lock_guard<std::mutex> lk(mu_);
    cfg_ = c;
  }
  uint64_t Budget() const { return uint64_t(kLiveWords) * 4u; }
  void SetBuffers(uint32_t* b0, uint32_t* b1, size_t cap_bytes) {
    std::lock_guard<std::mutex> lk(mu_);
    buf_[0] = b0, buf_[1] = b1;
    cap_words_ = cap_bytes / 4u;
  }
  // Recorder thread: one emitted ps6 pair of this frame.
  void Note(uint32_t frame, const float vs[12][4]) {
    LiveLamp l;
    if (!LiveLampOf(vs, l)) return;
    auto it = lamps_.find(l.key);
    if (it == lamps_.end()) {
      if (lamps_.size() >= size_t(cfg_.max_lamps) * 4u) return;
      l.first = l.last = l.changed = frame;
      l.seen = 1;
      for (int i = 0; i < 3; ++i) l.ref[i] = l.rgb[i];
      l.ref[3] = l.w;
      lamps_.emplace(l.key, l);
      return;
    }
    LiveLamp& e = it->second;
    if (e.last != frame) ++e.seen;
    e.last = frame;
    e.miss = 0;
    e.w = l.w;
    for (int i = 0; i < 3; ++i) e.rgb[i] = l.rgb[i];
    const float now[4] = {l.rgb[0], l.rgb[1], l.rgb[2], l.w};
    bool chg = false;
    for (int i = 0; i < 4; ++i)
      chg = chg || std::fabs(now[i] - e.ref[i]) > 0.1f * std::fmax(std::fabs(e.ref[i]), 1e-4f);
    if (chg) {
      e.changed = frame;
      for (int i = 0; i < 4; ++i) e.ref[i] = now[i];
    }
  }
  bool Static(const LiveLamp& e, uint32_t frame) const {
    return e.seen >= cfg_.stable && frame - e.changed >= cfg_.settle && e.w > 0.0f;
  }
  // Recorder thread, after a frame's notes: the world -> clip matrix of that frame (a mark's c8..c11, n5_plan.h
  // N5DFootOf's layout: w = m[3] x + m[7] y + m[11] z + m[15]). The next Frame() counts the lamps that stood well
  // inside this view and were not emitted.
  void View(uint32_t frame, const float m[16]) {
    for (int i = 0; i < 16; ++i)
      if (!std::isfinite(m[i])) return;
    std::memcpy(view_, m, sizeof(view_));
    view_frame_ = frame;
    have_view_ = true;
  }
  // Well inside the view: in front (2 .. 300 m of clip w) and within 0.6 of the half extent on both axes.
  static bool WellInView(const float m[16], const float p[3]) {
    const float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
    if (!(w > 2.0f) || !(w < 300.0f)) return false;
    const float x = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
    const float y = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
    return std::fabs(x) < 0.6f * w && std::fabs(y) < 0.6f * w;
  }
  // Recorder thread, once per D frame: adopts a finished image, starts a job when the static set or the camera
  // changed and a buffer is free, returns the frame's snapshot (nullptr: none yet).
  std::shared_ptr<const CitySnap> Frame(const float cam[3], uint64_t frame, std::string* log) {
    const uint32_t f32 = uint32_t(frame);
    // the lamps the last frame's view held and did not emit (the frame before this one: its notes are complete)
    if (have_view_ && view_frame_ + 1u == f32) {
      have_view_ = false;
      for (auto it = lamps_.begin(); it != lamps_.end();) {
        LiveLamp& e = it->second;
        if (e.last != view_frame_ && e.seen >= cfg_.stable && WellInView(view_, e.pos)) {
          if (++e.miss >= cfg_.miss) {
            it = lamps_.erase(it);
            ++missed_;
            sig_valid_ = false;
            continue;
          }
        }
        ++it;
      }
    }
    // the static set (and the leavers), every 4th frame
    if ((frame & 3u) == 0 || !sig_valid_) {
      uint64_t sig = 0;
      uint32_t n = 0;
      for (auto it = lamps_.begin(); it != lamps_.end();) {
        const LiveLamp& e = it->second;
        const uint32_t idle = f32 - e.last;
        const float dx = std::fabs(e.pos[0] - cam[0]), dy = std::fabs(e.pos[1] - cam[1]), dz = std::fabs(e.pos[2] - cam[2]);
        const float dmax = std::fmax(dx, std::fmax(dy, dz));
        if (idle > (e.seen >= cfg_.stable ? cfg_.keep : 2u * cfg_.stable + 8u) || dmax > cfg_.far_m) {
          it = lamps_.erase(it);
          continue;
        }
        if (Static(e, f32)) {
          ++n;
          if (dmax < cfg_.reach_m) sig += Mix(0x4C495645ull, e.key);
        }
        ++it;
      }
      sig_ = Mix(sig, 1);
      static_n_ = n;
      sig_valid_ = true;
    }
    std::unique_lock<std::mutex> lk(mu_);
    if (!buf_[0] || !buf_[1] || cap_words_ < kLiveWords) return nullptr;
    if (ready_) {
      const int old = active_ ? active_->buf : -1;
      if (old >= 0) free_at_[old] = frame + kCityRetireFrames;
      active_ = std::move(ready_);
      ready_.reset();
      if (log) *log = Describe("adopted", *active_);
    }
    const float mx = cam[0] - job_cam_[0], my = cam[1] - job_cam_[1], mz = cam[2] - job_cam_[2];
    const bool moved = !have_job_cam_ || mx * mx + my * my + mz * mz > cfg_.move_m * cfg_.move_m;
    const bool changed = sig_ != job_sig_;
    if (!busy_ && (moved || changed) && static_n_ && frame >= next_job_frame_) {
      const int b = active_ ? 1 - active_->buf : 0;
      if (frame >= free_at_[b]) {
        busy_ = true;
        job_.lamps.clear();
        for (const auto& kv : lamps_)
          if (Static(kv.second, uint32_t(frame)) && job_.lamps.size() < cfg_.max_lamps) job_.lamps.push_back(kv.second);
        // (a stable order: the image does not depend on the table's iteration order)
        std::sort(job_.lamps.begin(), job_.lamps.end(), [](const LiveLamp& a, const LiveLamp& b2) { return a.key < b2.key; });
        job_.buf = b;
        for (int i = 0; i < 3; ++i) job_.cam[i] = job_cam_[i] = cam[i];
        have_job_cam_ = true;
        job_sig_ = sig_;
        job_.gen = ++gen_;
        job_.h0 = cfg_.h0;
        job_.h1 = cfg_.h1;
        next_job_frame_ = frame + cfg_.min_gap;
        has_job_ = true;
        if (!worker_.joinable()) worker_ = std::thread([this] { Run(); });
        cv_.notify_one();
      }
    }
    return active_;
  }
  void DropBuffers() {
    std::unique_lock<std::mutex> lk(mu_);
    idle_cv_.wait(lk, [&] { return !busy_; });
    buf_[0] = buf_[1] = nullptr;
    cap_words_ = 0;
    active_.reset();
    ready_.reset();
    free_at_[0] = free_at_[1] = 0;
    have_job_cam_ = false;
    job_sig_ = ~0ull;
  }
  void WaitIdle() {
    std::unique_lock<std::mutex> lk(mu_);
    idle_cv_.wait(lk, [&] { return !busy_; });
  }
  void Stop() {
    {
      std::lock_guard<std::mutex> lk(mu_);
      stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
  }
  std::string Status() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!active_) return busy_ ? "live:building" : "live:idle";
    char b[160];
    std::snprintf(b, sizeof(b), "live:gen%llu:l%u/%u:n%u:%.1fms", (unsigned long long)active_->gen, active_->Lamps(),
                  active_->live.offered, active_->live.lit, double(active_->build_us) / 1000.0);
    return b;
  }
  static std::string Describe(const char* what, const CitySnap& s) {
    char b[320];
    std::snprintf(b, sizeof(b),
                  "live-field: %s gen %llu buf %d at %.0f,%.0f,%.0f: lamps %u of %u static (the rest outside the coarse "
                  "cascade), lit nodes %u, built %.1f ms",
                  what, (unsigned long long)s.gen, s.buf, s.cam[0], s.cam[1], s.cam[2], s.Lamps(), s.live.offered,
                  s.live.lit, double(s.build_us) / 1000.0);
    return b;
  }
  size_t TableSize() const { return lamps_.size(); }
  uint32_t Missed() const { return missed_; }  // lamps that left because the view held them and they were not emitted
  uint32_t StaticCount() const { return static_n_; }

 private:
  struct Job {
    std::vector<LiveLamp> lamps;
    int buf = 0;
    float cam[3] = {0, 0, 0};
    float h0 = 2.0f, h1 = 8.0f;
    uint64_t gen = 0;
  };
  void Run() {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
      cv_.wait(lk, [&] { return stop_ || has_job_; });
      if (stop_) return;
      Job job = std::move(job_);
      job_ = Job{};
      has_job_ = false;
      uint32_t* dst = buf_[job.buf];
      lk.unlock();
      auto snap = Build(job, dst);
      lk.lock();
      busy_ = false;
      ready_ = std::move(snap);
      idle_cv_.notify_all();
    }
  }
  std::shared_ptr<CitySnap> Build(const Job& job, uint32_t* dst) {
    const auto t0 = std::chrono::steady_clock::now();
    auto s = std::make_shared<CitySnap>();
    LiveCascade c[2];
    LiveCascadesAt(job.cam, job.h0, job.h1, c);
    std::vector<LiveLamp> in;
    in.reserve(job.lamps.size());
    for (const LiveLamp& l : job.lamps)
      if (LiveInside(l, c[1])) in.push_back(l);
    s->live.lit = LiveBuildImage(in, c, dst, acc_);
    s->live.on = true;
    s->live.offered = uint32_t(job.lamps.size());
    for (int l = 0; l < 2; ++l) {
      for (int i = 0; i < 3; ++i) s->live.origin[l][i] = c[l].origin[i];
      s->live.h[l] = c[l].h;
    }
    for (const LiveLamp& l : in) s->lamp_w[l.key] = l.w;
    s->gen = job.gen;
    s->buf = job.buf;
    s->words = dst;
    s->word_count = kLiveWords;
    for (int i = 0; i < 3; ++i) s->cam[i] = job.cam[i];
    s->build_us = uint64_t(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    return s;
  }

  // recorder thread only
  std::unordered_map<uint64_t, LiveLamp> lamps_;
  uint64_t sig_ = 0, job_sig_ = ~0ull;
  uint32_t static_n_ = 0;
  bool sig_valid_ = false;
  float view_[16] = {};
  uint32_t view_frame_ = 0, missed_ = 0;
  bool have_view_ = false;
  float job_cam_[3] = {0, 0, 0};
  bool have_job_cam_ = false;
  uint64_t next_job_frame_ = 0;
  // shared
  mutable std::mutex mu_;
  std::condition_variable cv_, idle_cv_;
  Config cfg_;
  uint32_t* buf_[2] = {nullptr, nullptr};
  size_t cap_words_ = 0;
  uint64_t free_at_[2] = {0, 0};
  std::shared_ptr<CitySnap> active_, ready_;
  Job job_;
  bool has_job_ = false, busy_ = false, stop_ = false;
  uint64_t gen_ = 0;
  std::thread worker_;
  std::vector<float> acc_;  // worker only
};

}  // namespace quest_bake
