#version 460
// quest/vr/gta4_vr_carblob_logic.h; quest/vr/gta4_vr_carblob.inc: the vertex stage of the blob sun shadow - one
// instanced quad per dropped caster (vkCmdDraw(6, count)), covering the eye-image pixels its blob can touch: the
// footprint (grown by the widest edge ramp) on the caster's mid plane, extruded by lmax away from the sun, projected
// through ps0's own pixel <-> world map for THIS eye (the camera origin c15 + c12 k, k = the push +160 eye vector the
// stereo tape pushes per eye). A corner behind the camera: the whole eye. An instance past the count collapses to a
// point. Mirrors gta4_vr_carblob_logic.h ToPixel / RectOf line by line.
// Build: bash quest/tools/carblob/build_carblob_shaders.sh -> quest_nd::kCarBlobVsSpv (spirv-opt -O, entry main).
layout(set = 2, binding = 0, std140) uniform CarBlob { uvec4 q[96]; } cb;
layout(push_constant, std430) uniform CarBlobPush { layout(offset = 160) vec4 eye; } cbp;

layout(location = 0) flat out uint cbEntry;

// the block (gta4_vr_carblob_logic.h kQ*)
#define kQC12 0u
#define kQC15 1u
#define kQSun 2u
#define kQShape 3u
#define kQRay0 5u
#define kQRayX 6u
#define kQRayY 7u
#define kQNdc 8u
#define kQSize 10u
#define kQHead 11u
#define kQMisc 12u
#define kQEntries 16u
#define kQPerEntry 5u
#define kMaxEntries 16u

vec4 F(uint i) { return uintBitsToFloat(cb.q[i]); }

// gta4_vr_carblob_logic.h ToPixel: nx rx + ny ry - t (X - o) = -ray0, front when t has the sign of lin
bool cbToPixel(vec3 X, vec3 o, out vec2 p) {
  vec3 rx = F(kQRayX).xyz, ry = F(kQRayY).xyz;
  vec3 a3 = o - X;
  vec3 b = -F(kQRay0).xyz;
  vec3 c23 = cross(ry, a3);
  float det = dot(rx, c23);
  float scale = sqrt(dot(rx, rx) * dot(ry, ry) * dot(a3, a3));
  p = vec2(0.0);
  if (!(abs(det) > 1e-6 * scale)) return false;
  float nx = dot(b, c23) / det;
  float ny = dot(rx, cross(b, a3)) / det;
  float t = dot(rx, cross(ry, b)) / det;
  if (!(t * F(kQMisc).x > 0.0) || isnan(nx) || isinf(nx) || isnan(ny) || isinf(ny)) return false;
  vec4 nm = F(kQNdc);
  p = (vec2(nx, ny) - nm.zw) / nm.xy;
  return !(any(isnan(p)) || any(isinf(p)));
}

void main() {
  uint inst = uint(gl_InstanceIndex), c = uint(gl_VertexIndex) % 6u;
  cbEntry = inst;
  uint count = min(cb.q[kQHead].x, kMaxEntries);
  if (inst >= count) {
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  vec4 sz = F(kQSize);
  vec4 sun = F(kQSun);
  vec4 shape = F(kQShape);
  uint base = kQEntries + kQPerEntry * inst;
  vec4 e0 = F(base), e1 = F(base + 1u), e2 = F(base + 2u);
  vec3 o = F(kQC15).xyz + F(kQC12).xyz * cbp.eye.xyz;
  float lmax = shape.x;
  float m = shape.y + shape.z * lmax;
  vec2 lo = vec2(1e30), hi = vec2(-1e30);
  bool full = false;
  for (uint k = 0u; k < 8u; ++k) {
    float sx = (k & 1u) != 0u ? 1.0 : -1.0;
    float sy = (k & 2u) != 0u ? 1.0 : -1.0;
    float sl = (k & 4u) != 0u ? lmax : 0.0;
    vec3 X = e0.xyz + sx * (e1.w + m) * e1.xyz + sy * (e2.w + m) * e2.xyz - sl * sun.xyz;
    vec2 p;
    if (!cbToPixel(X, o, p)) {
      full = true;
      break;
    }
    lo = min(lo, p);
    hi = max(hi, p);
  }
  if (full) {
    lo = vec2(0.0);
    hi = sz.xy;
  } else {
    lo = clamp(floor(lo), vec2(0.0), sz.xy);
    hi = clamp(ceil(hi), vec2(0.0), sz.xy);
  }
  // corners (0,0) (1,0) (0,1) / (1,0) (1,1) (0,1); the viewport is the whole eye image (0, 0, W, H)
  float cx = (c == 1u || c == 3u || c == 4u) ? 1.0 : 0.0;
  float cy = (c == 2u || c == 4u || c == 5u) ? 1.0 : 0.0;
  vec2 px = mix(lo, hi, vec2(cx, cy));
  gl_Position = vec4(px * sz.zw - 1.0, 0.0, 1.0);
}
