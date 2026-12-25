#version 460
// N5 D: the B module. ONE full-screen draw per frame at the lamp block's head inside the merged M1 HDR scope, carried
// by the frame's sun draw (its patched vs0, its primitive, its stage views, its eye push), as L (n5_lamps.frag): the
// pipeline is the carrier's with NO depth test and no depth write, the SUN'S STENCIL TEST restored (EQUAL ref 1,
// compare mask 1, write mask 0, KEEP: d810 is 0xFF on geometry and 0x80 on sky - the sky cull, n5_l.inc N5Pipeline),
// ONE / ONE ADD, colour mask RGB (alpha policy (a)), cull none and this module (key.nd_light_variant =
// quest_n5::kN5LampVariant 0x68 - L's - with the key's own stencil state: n5_list.h; the module stands in L's slot
// during B's re-record); the scissor = the bbox of the union of the B tiles within the B contributions' window scissor
// (n5_list.h N5DBScissor).
//
// Interface (the decoded ps0 final module's, as n5_lamps.frag): set 0 binding 0 sampler[], binding 1 texture2D[]
// (bindless; indices from the shared block), set 2 binding 1 = the D list v2 (64 KiB = uvec4[4096]; quest/n5/n5_list.h
// "(S0) D"; it replaces the carrier's PS bank), set 2 binding 2 = the carrier's shared block, push +160 = the eye
// vector k, inputs location 0 / 1 = vs0's uv / (ray, w = 1), output location 0 vec4.
// The body (tile -> count -> depth / sky -> bins -> lazy fetches -> families -> fp32 sum) is n5_lamps_d.glsl, shared
// with the host GPU equivalence harness (quest/n5/tests/n5d_equiv.comp).
// The fetches use textureLod(.., 0) (judge, the S0 admission: the census showed every G-buffer view at 1 mip, min ==
// mag; the renderer refuses the draw on a frame whose admission is not lod0).
// discard: only on the discard arm (header flag; gta4_quest_n5d_discard): an empty tile, the sky, and a zero sum write
// nothing. build_n5_shaders.sh allows OpKill in THIS module only (S2: its own build rule), with -O.
//
// Build: bash quest/tools/n5/build_n5_shaders.sh -> quest/n5/shaders/n5_shaders_spv.h (quest_nd::kN5LampsDFsSpv, entry
// point renamed to "shaderMain").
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
// (quest/n5/n5_list.h: kN5DListBytes = 65536, header 8 vec4, lamps at 8 (4 vec4 each), tiles at 1028, the pool at 1557)
layout(set = 2, binding = 1, std140) uniform N5List { uvec4 d[4096]; } n5;
layout(set = 2, binding = 2, std140) uniform N5Shared { uvec4 u[80]; } n5sh;
layout(push_constant, std430) uniform N5Push { layout(offset = 160) vec4 eye; } n5pc;

layout(location = 0) in vec4 n5InUv;   // vs0 v0: uv (unused: the families compute uv from gl_FragCoord)
layout(location = 1) in vec4 n5InRay;  // vs0 v1: (ray, w = 1)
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
  vec4 sum;
  if (n5dShade(gl_FragCoord.xy, vec4(n5InRay.xyz, n5InRay.w), sum) != 0u) discard;
  n5Out = sum;
}
