// G3 mode 3 "srgb": the calibration probe. Every texel of channel c writes probe candidate k of byte b (table texel
// (b, k), component c; rows 0..32 of the table image) with index = (y * W + x + layer * 7919 + c * 257) mod 8448, b =
// index & 255, k = index >> 8 (XrG3SrgbProbeIndex). The SRGB attachment stores what its encode makes of each
// candidate; the host builds T from the readback.
// Push constants: shift.x = layer, shift.y = W (calibration only; never a pre-recorded write).
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 1) uniform texture2D table;
layout(push_constant) uniform Push {
  ivec2 shift;
  ivec2 poke;
  int poke_on;
} pc;
layout(location = 0) out vec4 color;
float Candidate(uint base, uint c) {
  const uint index = (base + c * 257u) % 8448u;
  return texelFetch(table, ivec2(int(index & 255u), int(index >> 8)), 0)[c];
}
void main() {
  const uvec2 p = uvec2(gl_FragCoord.xy);
  const uint base = p.y * uint(pc.shift.y) + p.x + uint(pc.shift.x) * 7919u;
  color = vec4(Candidate(base, 0u), Candidate(base, 1u), Candidate(base, 2u), Candidate(base, 3u));
}
