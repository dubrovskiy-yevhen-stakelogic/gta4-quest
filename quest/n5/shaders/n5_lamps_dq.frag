#version 460
// N5 D: the fragment stage of B drawn as instanced quads over the NON-EMPTY 32 px tiles (gta4_quest_n5d_quads 1;
// n5_l.inc N5AtHead), our own pipeline on nd_pipeline_layout_ (quest/deferred/nd_af_window.inc: sets 0..1 and the push
// range of the draw layout, set 2 = nd_ubo_set_layout_ - binding 0 VS | FS, 1 FS, 2 VS | FS). The SAME body as the S2
// module (n5_lamps_d.glsl: tile -> count -> depth / sky -> z-bin -> lazy fetches -> families -> fp32 sum; the discard
// arm; the bdiag 2 flag), with the ANALYTIC ray in place of vs0's interpolated one: ray = (ray0 + nx ray_x) + ny ray_y,
// (nx, ny) = gl_FragCoord.xy * ndc_map.xy + ndc_map.zw (vs0's own affine map, nd_raymap.h NdSunMapsVs0; nd_ov.comp
// ndRayAt's operations and order, `precise`: no contraction, so the PC harness feeds the S2 module the very same bits -
// n5d_gpu_equiv.cpp).
// The pipeline: no depth test / write, the sun's stencil test (EQUAL ref 1, compare mask 1, write mask 0, KEEP; the
// values set dynamically before the draw), ONE / ONE ADD, colour mask RGB, cull none (n5_l.inc).
//
// Interface: set 0 binding 0 sampler[], binding 1 texture2D[] (the title's bindless arrays, bound by the carrier's
// state - layout-compatible sets 0..1), set 2 binding 0 = the quad block (uvec4[288]: the ray map, the quads; n5_list.h
// kN5DQuadBytes), binding 1 = the D list v2 (uvec4[4096]), binding 2 = the carrier's shared block (uvec4[80]); push +160
// the eye vector k (the right eye's through the stereo tape: the draw's push below 64 on this draw layout makes
// EnsureEye push each eye's block); no inputs; output location 0 vec4.
// Build: bash quest/tools/n5/build_n5_shaders.sh -> quest_nd::kN5LampsDQFsSpv (spirv-opt -O, entry main).
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_spirv_intrinsics : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_control_flow_attributes : require
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_vote : require
#extension GL_KHR_shader_subgroup_arithmetic : require

layout(early_fragment_tests) in;

layout(set = 0, binding = 0) uniform sampler n5Samplers[];
layout(set = 0, binding = 1) uniform texture2D n5Textures[];
layout(set = 2, binding = 0, std140) uniform N5Quads { uvec4 q[288]; } n5q;
layout(set = 2, binding = 1, std140) uniform N5List { uvec4 d[4096]; } n5;
layout(set = 2, binding = 2, std140) uniform N5Shared { uvec4 u[80]; } n5sh;
layout(push_constant, std430) uniform N5Push { layout(offset = 160) vec4 eye; } n5pc;

layout(location = 0) out vec4 n5Out;

uint ndSharedU(uint byte_offset);
vec4 n5dFetch(uint cs, vec2 uv) {
  uint ti = ndSharedU(0x000u + 4u * cs);  // (kNdSharedTex2dIndices)
  uint si = ndSharedU(0x1A0u + 4u * cs);  // (kNdSharedSamplerIndices)
  return textureLod(sampler2D(n5Textures[ti], n5Samplers[si]), uv, 0.0);
}
vec4 n5dEye() { return n5pc.eye; }

#include "n5_lamps_d.glsl"

void main() {
  vec4 r0 = uintBitsToFloat(n5q.q[0]);
  vec4 rx = uintBitsToFloat(n5q.q[1]);
  vec4 ry = uintBitsToFloat(n5q.q[2]);
  vec4 m = uintBitsToFloat(n5q.q[3]);
  precise float nx = gl_FragCoord.x * m.x + m.z;
  precise float ny = gl_FragCoord.y * m.y + m.w;
  precise vec3 ray = (r0.xyz + vec3(nx) * rx.xyz) + vec3(ny) * ry.xyz;
  vec4 sum;
  if (n5dShade(gl_FragCoord.xy, vec4(ray, r0.w), sum) != 0u) discard;
  n5Out = sum;
}
