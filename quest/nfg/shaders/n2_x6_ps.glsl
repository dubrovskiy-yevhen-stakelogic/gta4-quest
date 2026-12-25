#version 450
// quest/nfg/n2_cvars.inc N2X6Record: the fragment-stage decode probe. The 806 readers (deferred_lighting
// ps0/1/2/3/5/6/7 at s5, ps9/ps10 at s4) read .z through OpImageSampleImplicitLod with a Bias operand, POINT / CLAMP,
// with RelaxedPrecision decorations. Today they read 806 (RGBA8 UNORM, identity view: .z = B = the stencil byte s);
// with N2-MAT they read MAT (R8 UNORM through a {R,R,R,R} view: .z = R = s). This draw samples both, with the readers'
// own VkSampler (bound by the host), implicit LOD + Bias and mediump (-> RelaxedPrecision), and writes per texel
//   uvec4(floatBitsToUint(rgba.z), floatBitsToUint(r8.z), gates(rgba.z), gates(r8.z))
// into an R32G32B32A32_UINT 256 x 4 target. Rows 0..2: R8 holds s = x (Bias 0, +1, -1); row 3: R8 holds s ^ 1 (the
// control: every texel must differ). gates() is nd_light.glsl ndStencilGates' arithmetic (the gate st >= 128, low7 >=
// 7.9, |st - 3| < 0.1) in the same precision. The host requires bit-identical floats and gates on rows 0..2.
//
// Build: bash quest/tools/nfg/build_n2_shaders.sh -> quest/nfg/shaders/n2_shaders_spv.h (kN2X6PsSpv). Descriptor sets
// only (no buffer_reference: the Adreno PSB phi link bug).
precision mediump float;

layout(set = 0, binding = 0) uniform mediump sampler2D u_rgba;  // RGBA8 UNORM, B = s
layout(set = 0, binding = 1) uniform mediump sampler2D u_r8;    // R8 UNORM through {R,R,R,R}
layout(push_constant) uniform X6Push {
  highp float width;
  highp float height;
  highp float bias_up;
  highp float bias_down;
} pc;
layout(location = 0) out highp uvec4 o;

uint gates(mediump float z) {
  mediump float st = 255.0 * z;
  mediump float gate = st >= 128.0 ? 1.0 : 0.0;
  mediump float low7 = gate * -128.0 + st;
  uint g = 0u;
  if (gate != 0.0) g |= 1u;
  if (low7 >= 7.9) g |= 2u;
  if (0.1 > abs(st + -3.0)) g |= 4u;
  return g;
}

void main() {
  highp vec2 uv = gl_FragCoord.xy / vec2(pc.width, pc.height);
  highp int row = int(gl_FragCoord.y);
  mediump float bias = row == 1 ? pc.bias_up : (row == 2 ? pc.bias_down : 0.0);
  mediump vec4 a = texture(u_rgba, uv, bias);
  mediump vec4 b = texture(u_r8, uv, bias);
  highp float az = a.z;
  highp float bz = b.z;
  o = uvec4(floatBitsToUint(az), floatBitsToUint(bz), gates(a.z), gates(b.z));
}
