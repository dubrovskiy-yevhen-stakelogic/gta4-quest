#version 450
#extension GL_ARB_shader_stencil_export : require

// Q3SCOPY (quest/q3scopy/q3s_copy_logic.h): scene_depth_handoff_ps.glsl "in one touch".
// The pass begins with load ops DONT_CARE instead of CLEAR depth 0.0 / stencil 0x80, so every fragment is
// written: an empty scene sample gets the old clear values, a covered one what the old draw wrote. No discard.
// depth20e4 and the `packed` expression are the same text as in scene_depth_handoff_ps.glsl (pinned by
// quest/q3scopy/tests/run_q3s_copy_tests.sh). Header: bash quest/q3scopy/gen_q3s_copy_spv.sh.
layout(set = 0, binding = 0) uniform sampler2D source_image;
layout(push_constant) uniform SceneDepthConstants { uint float24; } constants;

// Same guest depth encoding as packed_depth_alias_ps.glsl. Classification is
// based on representable packed depth, not the source material stencil.
uint depth20e4(float depth) {
  if (!(depth > 0.0)) return 0u;
  uint bits = floatBitsToUint(depth);
  if (bits >= 0x3FFFFFF8u) return 0xFFFFFFu;
  if (bits < 0x38800000u) {
    uint shift = min(113u - (bits >> 23u), 24u);
    bits = (0x800000u | (bits & 0x7FFFFFu)) >> shift;
  } else {
    bits += 0xC8000000u;
  }
  return (bits >> 3u) & 0xFFFFFFu;
}

void main() {
  float depth = texelFetch(source_image, ivec2(gl_FragCoord.xy), 0).x;
  uint packed = constants.float24 != 0u ? depth20e4(depth)
      : uint(roundEven(clamp(depth, 0.0, 1.0) * 16777215.0));
  // Late fragment tests (no early_fragment_tests): depth ALWAYS + write, stencil ALWAYS / REPLACE with the
  // exported reference - 0x80 for an empty scene sample, 0xFF for a covered one.
  bool covered = packed != 0u;
  gl_FragDepth = covered ? depth : 0.0;
  gl_FragStencilRefARB = covered ? 0xFF : 0x80;
}
