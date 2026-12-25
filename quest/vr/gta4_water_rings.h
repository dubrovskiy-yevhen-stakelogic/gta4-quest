// WATER RINGS. The rings / foam round a swimmer (deferred_lighting technique "waterFx", sub_8234A600) are flat decals
// projected onto the depth buffer, each drawn as a box 6 m tall. Seen from a swimming eye ~40 of them lie in 15-30
// layers right under the camera and cost ~8 ms of GPU per frame (docks: 26 -> 19.5 ms without them).
// While sub_8234A600 runs, the vertex emitter hook (gta4_aspect_hooks.cpp sub_828C2290) edits them by a plan made here:
//   - the game always spawns two rings at one point: they become one with their joint opacity;
//   - rings that have almost faded out (alpha <= min_alpha / 255; the oldest and largest) are left out, and up to twice that
//     alpha the fade is steeper, so none of them pops;
//   - the box is a thin slab round the water surface: the decal lies there and nowhere else.
// Test prop: debug.gta4.water_rings "min_alpha,up,down,pairs" (metres), "0" = the game's own, empty = the defaults.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace gta4_water_rings {

struct Config {
  int min_alpha = 10;
  float up = 0.1f, down = 0.1f;
  int pairs = 1;
  bool On() const { return up > 0.0f && down > 0.0f; }
};

inline Config Parse(const char* text) {
  Config c;
  if (!text || !*text) return c;
  int a = 0, p = 0;
  float up = 0, down = 0;
  if (std::sscanf(text, "%d,%f,%f,%d", &a, &up, &down, &p) == 4 && a >= 0 && a <= 100 && up > 0.0f && up <= 3.0f && down > 0.0f &&
      down <= 3.0f)
    return {a, up, down, p != 0};
  return {0, 0.0f, 0.0f, 0};
}

struct Ring {  // one list element (guest +16 position, +44 age, +48 life, +52 opacity, +56 fade-in share)
  float x, y, z, age, life, opacity, fade_in;
};

// The 8-bit alpha the game gives the ring (0x8234A7EC..0x8234A978).
inline int Alpha(const Ring& r) {
  float share = r.age / r.life, part = r.fade_in;
  if (share >= part) share = 1.0f - share, part = 1.0f - part;
  const float a = share / part * r.opacity * 255.0f;
  return std::isfinite(a) ? std::clamp(int(a), 0, 255) : 0;
}

constexpr int kVertices = 20;   // per ring
constexpr int kMaxRings = 256;  // the game's pool

struct Plan {
  int count = 0;
  float x[kMaxRings], y[kMaxRings];
  uint8_t alpha[kMaxRings];  // 0 = left out

  // rings in drawing order
  void Add(const Config& c, const Ring& r) {
    if (count >= kMaxRings) return;
    int a = Alpha(r);
    const int k = count++;
    x[k] = r.x, y[k] = r.y;
    if (c.pairs && open_ >= 0 && open_z_ == r.z && x[open_] == r.x && y[open_] == r.y) {
      const int first = open_alpha_;
      alpha[open_] = Fade(c, first + a - first * a / 255);
      alpha[k] = 0;
      open_ = -1;
      return;
    }
    alpha[k] = Fade(c, a);
    open_ = k, open_alpha_ = a, open_z_ = r.z;
  }

 private:
  static uint8_t Fade(const Config& c, int a) {
    if (a <= c.min_alpha) return 0;
    return uint8_t(a < 2 * c.min_alpha ? 2 * (a - c.min_alpha) : a);
  }
  int open_ = -1, open_alpha_ = 0;
  float open_z_ = 0.0f;
};

struct Vertex {
  float x, y, z;     // world position of the box corner
  float cx, cy, cz;  // the ring's centre
  uint32_t color;    // alpha in the top byte
};

// Ring k of the batch. Returns true when it is left out (all its corners fall on its centre: nothing is rasterized).
// A ring the plan does not know (the list changed meanwhile) keeps the game's look.
inline bool Edit(const Config& c, const Plan& p, int k, Vertex& v) {
  if (k < 0 || k >= p.count || p.x[k] != v.cx || p.y[k] != v.cy) return false;
  if (!p.alpha[k]) {
    v.x = v.cx, v.y = v.cy, v.z = v.cz;
    return true;
  }
  v.color = (v.color & 0x00FFFFFFu) | uint32_t(p.alpha[k]) << 24;
  v.z = std::clamp(v.z, v.cz - c.down, v.cz + c.up);
  return false;
}

struct Scope {  // the thread that is inside sub_8234A600
  bool active = false;
  Config config;
  Plan plan;
  uint32_t vertices = 0, left_out = 0;
};
inline thread_local Scope t_scope;

}  // namespace gta4_water_rings
