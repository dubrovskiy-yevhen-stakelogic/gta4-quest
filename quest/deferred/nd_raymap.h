// The per-light screen -> view-ray map the O-V validator uses in place of the interpolated
// varying v0, the sun's provisional maps, the exclusion rectangle of an unsupported light,
// and the host-computed implicit LOD.
//
// Conventions, fixed from the dumped final SPIR-V (decoded/vs3_final.glsl / vs6_final.glsl,
// the output block that every control-flow copy shares):
//  * clip = P.x c8 + P.y c9 + P.z c10 + c11 (row-vector WVP, VS registers c8..c11);
//  * v0 = (lmul(P + (-c15e), -1), clip.w) with c15e = c15 + c12 * eye (left eye: eye = 0),
//    so v0.xyz / v0.w = (c15 - P) / w is constant along a view ray and the pixel shader
//    computes P = c15e + v0.xyz / (v0.w * lin). The map returns v0 normalized to w = 1,
//    based at the float matrix's own projection centre (see NdRayMapFromWvp);
//  * half-pixel convention (kNdConvHalfPixel, default ON): the final VS adds
//    shared+552 (half_pixel_offset_x/y) times w to clip.xy (`precise vec2 _45 = _955 * w;
//    _46 = pos.xy + _45`), with half_pixel_offset_x = +1 / logical_w and
//    half_pixel_offset_y = -1 / logical_h (GS BindCommonDrawState), then negates y
//    (`_1385.y = -_1385.y`), then applies the eye block (left: identity, 0);
//  * device ndc -> framebuffer: the effective VkViewport of the draw (SelectNativeViewport;
//    physical pixels, height may be negative): fb = v.xy + (ndc_dev + 1) * v.wh / 2.
//  So for an HDR image pixel centre p = gid + 0.5:
//    guest ndc.x = 2 (p.x - vx) / vw - 1 - hx
//    guest ndc.y = -(2 (p.y - vy) / vh - 1) - hy          (kNdConvFlipY drops the negation)
//
// Pure header: <cstdint>, <cmath>, <cstring> only; all inline.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_nd {

constexpr uint32_t kNdConvHalfPixel = 1, kNdConvFlipY = 2;
// The convention the final VS uses (see above); C XORs the debug flags into it.
constexpr uint32_t kNdConvDefault = kNdConvHalfPixel;

struct NdRayMap { float ray0[4], ray_x[4], ray_y[4], ndc_map[4]; bool ok; };

// How guest NDC maps to HDR image pixels for one draw.
struct NdScreenXform {
  float vx = 0, vy = 0, vw = 1, vh = 1;  // effective VkViewport (physical px)
  float hx = 0, hy = 0;                  // half-pixel clip offsets the VS adds (times w)
  bool flip_y = false;                   // debug: no y negation
};

// The half-pixel offsets exactly as BindCommonDrawState computes them (float math).
inline void NdHalfPixelOffsets(uint32_t logical_width, uint32_t logical_height, float out[2]) {
  out[0] = logical_width ? 1.0f / static_cast<float>(logical_width) : 0.0f;
  out[1] = logical_height ? -1.0f / static_cast<float>(logical_height) : 0.0f;
}

// vk_viewport: x, y, width, height of the VkViewport the draw used (physical px).
inline NdScreenXform NdMakeScreenXform(const float vk_viewport[4], uint32_t logical_width,
                                       uint32_t logical_height, uint32_t conv) {
  NdScreenXform x;
  x.vx = vk_viewport[0];
  x.vy = vk_viewport[1];
  x.vw = vk_viewport[2];
  x.vh = vk_viewport[3];
  if (conv & kNdConvHalfPixel) {
    float h[2];
    NdHalfPixelOffsets(logical_width, logical_height, h);
    x.hx = h[0];
    x.hy = h[1];
  }
  x.flip_y = (conv & kNdConvFlipY) != 0;
  return x;
}

// Fallback when only the requested (logical) viewport is known: SelectNativeViewport scales
// it by physical / logical (it can additionally clamp to device limits; prefer the real one).
inline void NdVkViewportFromRequested(const float requested[4], uint32_t logical_width,
                                      uint32_t logical_height, uint32_t width, uint32_t height,
                                      float out[4]) {
  const float sx = logical_width ? float(width) / float(logical_width) : 1.0f;
  const float sy = logical_height ? float(height) / float(logical_height) : 1.0f;
  out[0] = requested[0] * sx;
  out[1] = requested[1] * sy;
  out[2] = requested[2] * sx;
  out[3] = requested[3] * sy;
}

// guest ndc.xy = (gid + 0.5) * map.xy + map.zw
inline void NdNdcMap(const NdScreenXform& x, float map[4]) {
  const double vw = x.vw, vh = x.vh;
  map[0] = float(2.0 / vw);
  map[2] = float(-2.0 * double(x.vx) / vw - 1.0 - double(x.hx));
  if (!x.flip_y) {
    map[1] = float(-2.0 / vh);
    map[3] = float(2.0 * double(x.vy) / vh + 1.0 - double(x.hy));
  } else {
    map[1] = float(2.0 / vh);
    map[3] = float(-2.0 * double(x.vy) / vh - 1.0 - double(x.hy));
  }
}

// Image pixel (continuous) of a guest NDC point (inverse of NdNdcMap).
inline void NdNdcToPixel(const NdScreenXform& x, double nx, double ny, double out[2]) {
  out[0] = double(x.vx) + (nx + double(x.hx) + 1.0) * double(x.vw) * 0.5;
  const double dev_y = x.flip_y ? (ny + double(x.hy)) : -(ny + double(x.hy));
  out[1] = double(x.vy) + (dev_y + 1.0) * double(x.vh) * 0.5;
}

// c8_11: VS c8..c11 host floats, c8_11[4 r + j] = c(8 + r).j. c15: camera (VS c15; left eye).
//
// What the pixel shader receives: v0 = (c15 - Ps, ws), Ps = the light-volume surface point seen
// through the pixel (perspective-correct interpolation of affine attributes), so
//   v0.xyz / v0.w = (c15 - C) / ws - D(ndc),
// where C is the projection centre of the FLOAT matrix (clip.xyw (C) = 0) and D(ndc) the ray
// direction scaled to w = 1 (A D = (ndc.x, ndc.y, 1)). C differs from c15 by the float rounding
// of c11 / c15 (~1e-4 m at 3 km world coordinates; host test T8), so a map based on c15
// (c15 - P1, the spec's first form) is off by (c15 - C)(1/ws - 1): mm-level world-position errors
// at tens of metres. The map therefore returns
//   ray(ndc) = (c15 - C) * inv_ws + C - P1(ndc) = (c15 - C) * inv_ws - D(ndc),
// with inv_ws an estimate of 1 / ws of the rasterized volume surface (NdLightInvWsEstimate;
// 0 = none); the residual is (c15 - C)(1/ws - inv_ws).
// Solved in double precision; ray(ndc) = ray0 + ndc.x ray_x + ndc.y ray_y.
inline NdRayMap NdRayMapFromWvp(const float c8_11[16], const float c15[4], const NdScreenXform& x,
                                double inv_ws = 0.0) {
  NdRayMap m{};
  const double a00 = c8_11[0], a01 = c8_11[4], a02 = c8_11[8];   // clip.x = P . (c8.x, c9.x, c10.x)
  const double a10 = c8_11[1], a11 = c8_11[5], a12 = c8_11[9];   // clip.y
  const double a20 = c8_11[3], a21 = c8_11[7], a22 = c8_11[11];  // clip.w
  const double det = a00 * (a11 * a22 - a12 * a21) - a01 * (a10 * a22 - a12 * a20) +
                     a02 * (a10 * a21 - a11 * a20);
  if (!(std::fabs(det) > 1e-30) || !std::isfinite(det)) {
    m.ok = false;
    return m;
  }
  const double inv[3][3] = {
      {(a11 * a22 - a12 * a21) / det, (a02 * a21 - a01 * a22) / det, (a01 * a12 - a02 * a11) / det},
      {(a12 * a20 - a10 * a22) / det, (a00 * a22 - a02 * a20) / det, (a02 * a10 - a00 * a12) / det},
      {(a10 * a21 - a11 * a20) / det, (a01 * a20 - a00 * a21) / det, (a00 * a11 - a01 * a10) / det}};
  const double bc[3] = {-double(c8_11[12]), -double(c8_11[13]), -double(c8_11[15])};
  for (int i = 0; i < 3; ++i) {
    const double centre = inv[i][0] * bc[0] + inv[i][1] * bc[1] + inv[i][2] * bc[2];  // C
    const double d0 = inv[i][2];                                                      // D(0, 0)
    m.ray0[i] = float((double(c15[i]) - centre) * inv_ws - d0);
    m.ray_x[i] = float(-inv[i][0]);
    m.ray_y[i] = float(-inv[i][1]);
  }
  m.ray0[3] = 1.0f;
  m.ray_x[3] = 0.0f;
  m.ray_y[3] = 0.0f;
  NdNdcMap(x, m.ndc_map);
  m.ok = std::isfinite(m.ray0[0]) && std::isfinite(m.ray0[1]) && std::isfinite(m.ray0[2]) &&
         std::isfinite(m.ray_x[0]) && std::isfinite(m.ray_y[0]);
  return m;
}

// Projection centre C of the float matrix (clip.x = clip.y = clip.w = 0); false if singular.
inline bool NdProjectionCentre(const float c8_11[16], double out[3]) {
  const double a00 = c8_11[0], a01 = c8_11[4], a02 = c8_11[8];
  const double a10 = c8_11[1], a11 = c8_11[5], a12 = c8_11[9];
  const double a20 = c8_11[3], a21 = c8_11[7], a22 = c8_11[11];
  const double det = a00 * (a11 * a22 - a12 * a21) - a01 * (a10 * a22 - a12 * a20) +
                     a02 * (a10 * a21 - a11 * a20);
  if (!(std::fabs(det) > 1e-30) || !std::isfinite(det)) return false;
  const double b[3] = {-double(c8_11[12]), -double(c8_11[13]), -double(c8_11[15])};
  // Cramer's rule.
  out[0] = (b[0] * (a11 * a22 - a12 * a21) - a01 * (b[1] * a22 - a12 * b[2]) + a02 * (b[1] * a21 - a11 * b[2])) / det;
  out[1] = (a00 * (b[1] * a22 - a12 * b[2]) - b[0] * (a10 * a22 - a12 * a20) + a02 * (a10 * b[2] - b[1] * a20)) / det;
  out[2] = (a00 * (a11 * b[2] - b[1] * a21) - a01 * (a10 * b[2] - b[1] * a20) + b[0] * (a10 * a21 - a11 * a20)) / det;
  return true;
}

// Estimate of 1 / ws for a local light volume (centre, radius from the VS bank): the view
// depth of the rasterized surface is near the centre's w when the camera is outside the
// volume, and of the order of the radius when inside.
inline double NdLightInvWsEstimate(const float c8_11[16], const float centre[3], float radius) {
  const double w = double(centre[0]) * c8_11[3] + double(centre[1]) * c8_11[7] +
                   double(centre[2]) * c8_11[11] + c8_11[15];
  const double r = std::fabs(double(radius));
  const double est = std::fmax(std::fmax(w, r), 1.0);
  return std::isfinite(est) ? 1.0 / est : 0.0;
}

// The ray the GPU evaluates for image pixel gid (fp32, the same operation order as
// nd_ov.comp's ndRayAt): host tests and debug dumps.
inline void NdRayAt(const NdRayMap& m, uint32_t gx, uint32_t gy, float out[3]) {
  const float px = float(gx) + 0.5f, py = float(gy) + 0.5f;
  const float nx = px * m.ndc_map[0] + m.ndc_map[2];
  const float ny = py * m.ndc_map[1] + m.ndc_map[3];
  for (int i = 0; i < 3; ++i) out[i] = (m.ray0[i] + nx * m.ray_x[i]) + ny * m.ray_y[i];
}

// Fallback for a global whose VS is not the hashed vs0 (NdSunMapsVs0 below is the real one).
// Sun (ps0) varyings: v0.xy = uv, v1 = (ray, 1). PROVISIONAL until vs0 is dumped and decoded
// (amendment C6: vs0 reads only c12-c14 gViewInverse, c208 gooDeferredLightScreenSize and c209
// gDeferredProjParams; vs_c12_14 / vs_c208_209 are accepted for that future derivation and
// unused now). Until then: uv = (pixel centre - viewport origin) / viewport size, and the ray
// map is borrowed from a local light of the same block (`local`; kNdGpuRayFromLocal), exact in
// real arithmetic because ps0 and the locals share gDeferredProjParams. Returns false when no
// local map is available (skip `no-ray`).
inline bool NdSunMaps(const float* vs_c12_14, const float* vs_c208_209, const NdScreenXform& x,
                      const NdRayMap* local, float uv_map[4], NdRayMap* ray) {
  (void)vs_c12_14;
  (void)vs_c208_209;
  uv_map[0] = float(1.0 / double(x.vw));
  uv_map[1] = float(1.0 / double(x.vh));
  uv_map[2] = float(-double(x.vx) / double(x.vw));
  uv_map[3] = float(-double(x.vy) / double(x.vh));
  if (!local || !local->ok) return false;
  *ray = *local;
  return true;
}

// Xenos legacy flush of vs0's 0.5 * c208.zw: an operand with exponent field 0 (zero or
// denormal) gives +0 (the final module's bitcast select).
inline float NdVs0HalfScreen(float c) {
  uint32_t bits;
  std::memcpy(&bits, &c, 4);
  return (bits & 0x7F800000u) == 0 ? 0.0f : c * 0.5f;
}

// The globals' maps from vs0 itself (D4; NdSunVsSupported, nd_light_families.h). vs0 writes
//   v0.xy = (0.5 c208.z' + a.x, 0.5 c208.w' + (1 - a.y)),  v1 = (-(n.x c209.x) c12 - (n.y c209.y) c13 + c14, 1)
// with n = 2 a - 1 the guest clip xy (w = 1), so both are affine in the guest NDC n, which
// NdNdcMap gives per image pixel (it already contains the half-pixel offset shared+552 and the
// y negation, the same convention as vs3). Hence, with the guest NDC n of the pixel centre:
//   uv.x = (n.x + 1) / 2 + 0.5 c208.z'           (= (p.x - vx) / vw + 0.5 (c208.z - 1 / lw))
//   uv.y = (1 - n.y) / 2 + 0.5 c208.w'           (= (p.y - vy) / vh + 0.5 (c208.w - 1 / lh))
//   ray  = c14 + n.x (-c209.x c12) + n.y (-c209.y c13)
// (map coefficients in double, rounded once). The guest interpolates the per-vertex v0 / v1 of
// its full-screen primitive; the validator evaluates the same affine function per pixel in
// fp32: equal in real arithmetic, not bitwise (an interpolation ULP or so).
// vs_c12_14: VS c12..c14 (12 floats); vs_c208_209: VS c208..c209 (8 floats).
inline bool NdSunMapsVs0(const float* vs_c12_14, const float* vs_c208_209, const NdScreenXform& x,
                         float uv_map[4], NdRayMap* ray) {
  if (!vs_c12_14 || !vs_c208_209 || !(x.vw != 0.0f) || !(x.vh != 0.0f)) return false;
  // Guest NDC per pixel centre p: n = p * nm.xy + nm.zw (NdNdcMap, here in double).
  const double vw = x.vw, vh = x.vh;
  const double nm0 = 2.0 / vw, nm2 = -2.0 * double(x.vx) / vw - 1.0 - double(x.hx);
  const double nm1 = x.flip_y ? 2.0 / vh : -2.0 / vh;
  const double nm3 = x.flip_y ? (-2.0 * double(x.vy) / vh - 1.0 - double(x.hy))
                              : (2.0 * double(x.vy) / vh + 1.0 - double(x.hy));
  const double hz = NdVs0HalfScreen(vs_c208_209[2]), hw = NdVs0HalfScreen(vs_c208_209[3]);
  uv_map[0] = float(0.5 * nm0);
  uv_map[2] = float(0.5 * (nm2 + 1.0) + hz);
  uv_map[1] = float(-0.5 * nm1);
  uv_map[3] = float(0.5 * (1.0 - nm3) + hw);
  const double px = double(vs_c208_209[4]), py = double(vs_c208_209[5]);  // c209.xy
  for (int i = 0; i < 3; ++i) {
    ray->ray0[i] = vs_c12_14[8 + i];                                  // c14
    ray->ray_x[i] = float(-(px * double(vs_c12_14[0 + i])));         // -c209.x c12
    ray->ray_y[i] = float(-(py * double(vs_c12_14[4 + i])));         // -c209.y c13
  }
  ray->ray0[3] = 1.0f;  // v1.w
  ray->ray_x[3] = 0.0f;
  ray->ray_y[3] = 0.0f;
  NdNdcMap(x, ray->ndc_map);
  ray->ok = std::isfinite(ray->ray0[0]) && std::isfinite(ray->ray0[1]) && std::isfinite(ray->ray0[2]) &&
            std::isfinite(ray->ray_x[0]) && std::isfinite(ray->ray_x[1]) && std::isfinite(ray->ray_x[2]) &&
            std::isfinite(ray->ray_y[0]) && std::isfinite(ray->ray_y[1]) && std::isfinite(ray->ray_y[2]) &&
            std::isfinite(uv_map[2]) && std::isfinite(uv_map[3]);
  return ray->ok;
}

// The guest's vs0 for one vertex (host twin of the decoded module, fp32, same operation order;
// host tests): a = the position attribute .xy. out_v0[2] = uv, out_v1[3] = ray.
inline void NdVs0Vertex(const float* vs_c12_14, const float* vs_c208_209, float ax, float ay,
                        float out_v0[2], float out_v1[3]) {
  const float nx = ax + -1.0f, ny = ay + -1.0f;            // _27 = a - 1
  const float n2x = nx + ax, n2y = ny + ay;                // _141.yz = (a - 1) + a
  out_v0[0] = NdVs0HalfScreen(vs_c208_209[2]) + ax;        // _141.x
  out_v0[1] = NdVs0HalfScreen(vs_c208_209[3]) + (1.0f - ay);  // _106.x
  const float k_y = n2y * vs_c208_209[5];                  // _164.x = n.y c209.y
  const float k_x = n2x * vs_c208_209[4];                  // _164.y = n.x c209.x
  for (int i = 0; i < 3; ++i) {
    const float t = (-k_y) * vs_c12_14[4 + i] + vs_c12_14[8 + i];  // _197
    out_v1[i] = (-k_x) * vs_c12_14[0 + i] + t;                     // _220
  }
}

// Conservative image-pixel rect [x0, x1) x [y0, y1) of a sphere (exclusion of unsupported
// locals). x0 > x1 (all pixels) when it crosses the plane w = 0 or the matrix is singular.
inline void NdSphereRect(const float c8_11[16], const float centre[3], float radius,
                         const NdScreenXform& x, float rect[4]) {
  double mn[2] = {1e300, 1e300}, mx[2] = {-1e300, -1e300};
  const double r = std::fabs(double(radius));
  for (int corner = 0; corner < 8; ++corner) {
    const double p[3] = {centre[0] + ((corner & 1) ? r : -r), centre[1] + ((corner & 2) ? r : -r),
                         centre[2] + ((corner & 4) ? r : -r)};
    double clip[4];
    for (int j = 0; j < 4; ++j)
      clip[j] = p[0] * c8_11[j] + p[1] * c8_11[4 + j] + p[2] * c8_11[8 + j] + c8_11[12 + j];
    if (!(clip[3] > 1e-6) || !std::isfinite(clip[0]) || !std::isfinite(clip[1])) {
      rect[0] = 1.0f;
      rect[1] = 1.0f;
      rect[2] = 0.0f;
      rect[3] = 0.0f;
      return;
    }
    double px[2];
    NdNdcToPixel(x, clip[0] / clip[3], clip[1] / clip[3], px);
    for (int k = 0; k < 2; ++k) {
      mn[k] = std::fmin(mn[k], px[k]);
      mx[k] = std::fmax(mx[k], px[k]);
    }
  }
  rect[0] = float(std::floor(mn[0]) - 2.0);
  rect[1] = float(std::floor(mn[1]) - 2.0);
  rect[2] = float(std::ceil(mx[0]) + 2.0);
  rect[3] = float(std::ceil(mx[1]) + 2.0);
}

// Implicit LOD the hardware derives for a screen-aligned fetch (amendment C4): texels per
// physical pixel along x / y. Exactly 0 when both are 1 within 2^-22 (eye-size G-buffer at
// fragScale 1), so min/mag selection is not perturbed by host rounding.
inline float NdImplicitLod(double texels_per_px_x, double texels_per_px_y) {
  const double rho = std::fmax(std::fabs(texels_per_px_x), std::fabs(texels_per_px_y));
  if (!(rho > 0.0) || !std::isfinite(rho)) return 0.0f;
  if (std::fabs(rho - 1.0) <= std::ldexp(1.0, -22)) return 0.0f;
  return float(std::log2(rho));
}

// Local families: uv = (|pix| + 0.51) * cScreen.zw with pix = (gl_FragCoord - 0.5) * fragScale,
// so d uv / d px = fragScale * cScreen.zw (cScreen = PS c208, ps14: c212).
inline float NdLocalStageLod(const float frag_scale[2], float cscreen_z, float cscreen_w,
                             uint32_t tex_width, uint32_t tex_height) {
  return NdImplicitLod(double(frag_scale[0]) * double(cscreen_z) * double(tex_width),
                       double(frag_scale[1]) * double(cscreen_w) * double(tex_height));
}

// Sun: uv = (gid + 0.5) * uv_map.xy + uv_map.zw (provisional).
inline float NdSunStageLod(const float uv_map[4], uint32_t tex_width, uint32_t tex_height) {
  return NdImplicitLod(double(uv_map[0]) * double(tex_width), double(uv_map[1]) * double(tex_height));
}

}  // namespace quest_nd
