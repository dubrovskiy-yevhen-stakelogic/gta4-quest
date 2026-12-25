#version 450
// quest/nfg/n2_cvars.inc: P1' - the stencil byte snapshot MAT (R8_UNORM, sampled through a {R,R,R,R} view in 806's
// slot) written from the same stencil view P1 (packed_depth_alias_ps.glsl) reads. P1 stores raw[0] = float(s) /
// 255.0 into an RGBA8 UNORM channel (B under the fetch swizzle 0x60A); this stores the same float into R8 UNORM:
// the same quantisation, so the stored byte is s. The depth is not read at all (binding 0 of the shared set layout
// stays unused).
//
// Negative controls (push constant `flags`, gta4_quest_n2_neg with gta4_quest_n2 bit 128; never in fps runs):
//   1 c1: s ^ 0x80 (the gate bit)   2 c2: s ^ 0x08   3 c3: s == 3 -> 2
//
// Build: bash quest/tools/nfg/build_n2_shaders.sh -> quest/nfg/shaders/n2_shaders_spv.h (kN2MatPsSpv).

layout(set = 0, binding = 1) uniform usampler2D source_stencil;
// The layout of NativeResolveConversionConstants (graphics_system.h): only `flags` is read.
layout(push_constant) uniform MatConstants {
  ivec2 source_origin;
  ivec2 destination_origin;
  uint source_guest_sample_type;
  uint requested_guest_sample_type;
  uint destination_guest_sample_type;
  uint sample_select;
  uint mode;
  uint physical_source_sample_type;
  uint physical_destination_sample_type;
  uint flags;
  uvec2 source_extent;
  uvec2 destination_extent;
} mat_constants;
layout(location = 0) out vec4 output_color;

void main() {
  uint s = texelFetch(source_stencil, ivec2(gl_FragCoord.xy), 0).r & 255u;
  const uint neg = mat_constants.flags;
  if (neg == 1u) s ^= 0x80u;
  else if (neg == 2u) s ^= 0x08u;
  else if (neg == 3u && s == 3u) s = 2u;
  output_color = vec4(float(s) / 255.0);
}
