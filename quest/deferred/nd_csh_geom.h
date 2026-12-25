// P-C1 (renderer glue quest/deferred/nd_sh_probe.inc, gta4_quest_cull_sh): the geometry of the shadow-caster
// census, std only (host test quest/m28/tests/csh_tests.cpp).
//
// A caster is OUTSIDE a frustum when the convex hull of its 8 world corners and of the same corners moved by
// `sweep` metres along the light's travel direction lies entirely on the outer side of one of the frustum's
// planes (a separating plane: sufficient, never claims "outside" for a hull that reaches the frustum). With an
// infinite sweep the hull is outside a plane only if the light does not travel towards that plane's inside.
// The planes are the four side planes through the apex and a near plane through it, each moved out by
// margin_m metres; the side angles are widened by margin_deg. Everything conservative: the census gives a
// LOWER bound on the share a real cull could take (a far plane / the shadow cascades' far bound are not used).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace quest_nd {

struct NdCshFrustum {
  float apex[3] = {0, 0, 0};
  float n[5][3] = {};  // unit normals, inside: dot(n, x - apex) >= -margin
  bool valid = false;
};

inline void NdCshNormalize(float v[3]) {
  const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (l > 0) {
    v[0] /= l;
    v[1] /= l;
    v[2] /= l;
  }
}

// R, U, F: unit right, up, front of the view. Tangents of the half angles: left < 0 < right,
// down < 0 < up. margin_deg widens every side (capped below 89 degrees from the axis).
inline NdCshFrustum NdCshMakeFrustum(const float apex[3], const float R[3], const float U[3], const float F[3],
                                     float left, float right, float down, float up, float margin_deg) {
  NdCshFrustum f;
  if (!(left < right) || !(down < up)) return f;
  const float m = margin_deg * 0.01745329252f, cap = 89.0f * 0.01745329252f;
  const auto widen = [&](float t, float sign) {
    const float a = std::clamp(std::atan(t) + sign * m, -cap, cap);
    return std::tan(a);
  };
  const float l = widen(left, -1.0f), r = widen(right, 1.0f), d = widen(down, -1.0f), u = widen(up, 1.0f);
  for (int k = 0; k < 3; ++k) {
    f.apex[k] = apex[k];
    f.n[0][k] = r * F[k] - R[k];  // x <= r z
    f.n[1][k] = R[k] - l * F[k];  // x >= l z
    f.n[2][k] = u * F[k] - U[k];  // y <= u z
    f.n[3][k] = U[k] - d * F[k];  // y >= d z
    f.n[4][k] = F[k];             // z >= 0
  }
  for (auto& n : f.n) NdCshNormalize(n);
  f.valid = true;
  return f;
}

// The 8 world corners of an object-space box through a RAGE row-vector world matrix (c0..c3 = rows,
// c[r * 4 + j]): w_j = x c0.j + y c1.j + z c2.j + c3.j. False when a corner is not finite.
inline bool NdCshWorldCorners(const float mn[3], const float mx[3], const float c[16], float out[8][3]) {
  for (int k = 0; k < 8; ++k) {
    const float p[3] = {(k & 1) ? mx[0] : mn[0], (k & 2) ? mx[1] : mn[1], (k & 4) ? mx[2] : mn[2]};
    for (int j = 0; j < 3; ++j) {
      out[k][j] = p[0] * c[0 * 4 + j] + p[1] * c[1 * 4 + j] + p[2] * c[2 * 4 + j] + c[3 * 4 + j];
      if (!std::isfinite(out[k][j])) return false;
    }
  }
  return true;
}

// dir: unit direction the light travels (minus the direction to the sun). sweep < 0: infinite.
inline bool NdCshOutside(const NdCshFrustum& f, const float corners[8][3], const float dir[3], float sweep,
                         float margin_m) {
  if (!f.valid) return false;
  for (const auto& n : f.n) {
    float most = -INFINITY;
    for (int k = 0; k < 8; ++k)
      most = std::max(most, n[0] * (corners[k][0] - f.apex[0]) + n[1] * (corners[k][1] - f.apex[1]) +
                                n[2] * (corners[k][2] - f.apex[2]));
    const float toward = n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2];
    if (sweep < 0) {
      if (toward > 0) continue;  // the shadow travels towards this plane's inside: never separated
    } else if (toward > 0) {
      most += sweep * toward;
    }
    if (most < -margin_m) return true;
  }
  return false;
}

// Triangles of a guest draw (xenos::PrimitiveType: 4 list, 5 fan, 6 strip, 8 rectangle list -- 3 vertices per
// rectangle, drawn as 2 triangles --, 13 quad list).
inline uint32_t NdCshTriangles(uint32_t prim, uint32_t count) {
  switch (prim) {
    case 4: return count / 3;
    case 8: return count / 3 * 2;
    case 5: case 6: return count >= 3 ? count - 2 : 0;
    case 13: return count / 4 * 2;
    default: return 0;
  }
}

}  // namespace quest_nd
