#version 460
// quest/vr/gta4_vr_carblob_logic.h; quest/vr/gta4_vr_carblob.inc: the fragment stage of the blob sun shadow, drawn
// right after the sun carrier ps0 in the HDR scope with our own pipeline on nd_pipeline_layout_ (sets 0..1 = the
// carrier's bindless arrays, layout-compatible; set 2 = nd_ubo_set_layout_, binding 0 = the block): blend ZERO /
// SRC_COLOR, RGB writes only, the sun's stencil test (EQUAL ref 1, compare mask 1: no sky), no depth test. Per pixel: P
// as ps0 rebuilds it (nd_light.glsl ndPs0: uv from vs0's map, depth = the carrier's stage 4, lin = depth c208.z +
// c208.w, the analytic ray of nd_raymap.h NdSunMapsVs0, P = (c15 + c12 k) + ray / (lin ray0.w)); then the blob test of
// the instance's caster (gta4_vr_carblob_logic.h PixelMask, line by line); output 1 - k_eff mask (the blend multiplies
// the HDR colour by it). discard where the blob does not reach (dst untouched).
// Build: bash quest/tools/carblob/build_carblob_shaders.sh -> quest_nd::kCarBlobFsSpv (spirv-opt -O, entry main).
#extension GL_EXT_nonuniform_qualifier : require

layout(early_fragment_tests) in;

layout(set = 0, binding = 0) uniform sampler cbSamplers[];
layout(set = 0, binding = 1) uniform texture2D cbTextures[];
layout(set = 2, binding = 0, std140) uniform CarBlob { uvec4 q[96]; } cb;
layout(push_constant, std430) uniform CarBlobPush { layout(offset = 160) vec4 eye; } cbp;

layout(location = 0) flat in uint cbEntry;
layout(location = 0) out vec4 cbOut;

#define kQC12 0u
#define kQC15 1u
#define kQSun 2u
#define kQShape 3u
#define kQC208 4u
#define kQRay0 5u
#define kQRayX 6u
#define kQRayY 7u
#define kQNdc 8u
#define kQUv 9u
#define kQHead 11u
#define kQMisc 12u
#define kQEntries 16u
#define kQPerEntry 5u
#define kMaxEntries 16u

vec4 F(uint i) { return uintBitsToFloat(cb.q[i]); }

// gta4_vr_carblob_logic.h RoundRectSd
float cbRoundRectSd(vec2 q, float hx, float hy, float round) {
  float rr = min(round, min(hx, hy));
  vec2 a = abs(q) - vec2(hx - rr, hy - rr);
  vec2 o = max(a, vec2(0.0));
  return sqrt(o.x * o.x + o.y * o.y) + min(max(a.x, a.y), 0.0) - rr;
}

void main() {
  uvec4 head = cb.q[kQHead];
  uint inst = cbEntry;
  if (inst >= min(head.x, kMaxEntries)) discard;
  vec2 pc = gl_FragCoord.xy;
  // ps0's uv and depth (stage 4 of the carrier: the bindless indices of its shared block)
  vec4 um = F(kQUv);
  vec2 uv = pc * um.xy + um.zw;
  float depth = textureLod(sampler2D(cbTextures[head.y], cbSamplers[head.z]), uv, 0.0).x;
  if (depth == 0.0) discard;  // sky (the stencil test already skips it)
  vec4 c208 = F(kQC208);
  float lin = depth * c208.z + c208.w;
  vec4 nm = F(kQNdc);
  float nx = pc.x * nm.x + nm.z;
  float ny = pc.y * nm.y + nm.w;
  vec4 r0 = F(kQRay0);
  vec3 ray = (r0.xyz + vec3(nx) * F(kQRayX).xyz) + vec3(ny) * F(kQRayY).xyz;
  float rcp = 1.0 / (lin * r0.w);
  vec3 P = (F(kQC15).xyz + F(kQC12).xyz * cbp.eye.xyz) + ray * vec3(rcp);
  // gta4_vr_carblob_logic.h PixelMask
  uint base = kQEntries + kQPerEntry * inst;
  vec4 e0 = F(base), e1 = F(base + 1u), e2 = F(base + 2u), e3 = F(base + 3u), e4 = F(base + 4u);
  vec4 sun = F(kQSun), shape = F(kQShape), misc = F(kQMisc);
  vec3 d = P - e0.xyz;
  float lx = dot(d, e1.xyz), ly = dot(d, e2.xyz), lz = dot(d, e3.xyz);
  if (abs(lx) <= e1.w * misc.y && abs(ly) <= e2.w * misc.y && lz <= e3.w && lz >= -e4.x) discard;  // the own box
  float den = dot(sun.xyz, e3.xyz);
  if (!(den >= misc.z)) discard;
  float t = -lz / den;
  float lmax = shape.x;
  if (!(t > 0.0) || !(t < lmax)) discard;
  vec2 q = vec2(lx + t * dot(sun.xyz, e1.xyz), ly + t * dot(sun.xyz, e2.xyz));
  float soft = shape.y + shape.z * t;
  float sd = cbRoundRectSd(q, e1.w, e2.w, e0.w);
  float s = clamp(0.5 - sd / (2.0 * soft), 0.0, 1.0);
  float m = s * s * (3.0 - 2.0 * s);
  float fade = clamp((lmax - t) / (shape.w * lmax), 0.0, 1.0);
  float mask = m * fade;
  if (!(mask > 0.0)) discard;
  cbOut = vec4(vec3(1.0 - sun.w * mask), 1.0);
}
