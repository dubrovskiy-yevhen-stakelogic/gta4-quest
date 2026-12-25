#version 450
// Lum native, scope B (quest/title/nd_lum_native.h KernelB): L1 (R32F) -> the 5x5 level (R32F, the D3D texture of
// postfx+48 = 861 / 862, or the oracle's scratch) = the guest's 857 -> 858 -> 859 -> 861 levels. Per
// texel: 64 hardware-bilinear taps of L1 at the 40 x 40 texel centres (c857's tap), the 857 -> 858 resolve's mean, the
// 859 and 861 corner taps. Fixed 64 taps: bounded.
layout(set = 0, binding = 0) uniform sampler2D l1;  // linear, clamp
layout(location = 0) out float o_lum;

float v857(ivec2 k) { return textureLod(l1, (vec2(k) + 0.5) * (1.0 / 40.0), 0.0).r; }
float v858(ivec2 m) {
  const ivec2 b = m * 2;
  return (((v857(b) + v857(b + ivec2(0, 1))) + v857(b + ivec2(1, 0))) + v857(b + ivec2(1, 1))) * 0.25;
}
float corner(float a00, float a10, float a01, float a11) {
  const float top = a00 + (a10 - a00) * 0.5;
  const float bot = a01 + (a11 - a01) * 0.5;
  return top + (bot - top) * 0.5;
}
float v859(ivec2 n) {
  const ivec2 b = n * 2;
  return corner(v858(b), v858(b + ivec2(1, 0)), v858(b + ivec2(0, 1)), v858(b + ivec2(1, 1)));
}
void main() {
  const ivec2 b = ivec2(gl_FragCoord.xy) * 2;
  o_lum = corner(v859(b), v859(b + ivec2(1, 0)), v859(b + ivec2(0, 1)), v859(b + ivec2(1, 1)));
}
