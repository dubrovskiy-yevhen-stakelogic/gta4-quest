#version 450
// Lum native, scope A (quest/title/nd_lum_native.h KernelA): 849 (RGBA16F, W2 x H2) -> L1 (R32F, W2/8 x H2/8) = the
// guest's 853 -> 854 -> 855 levels in one pass. Per L1 texel: 16 hardware-bilinear taps at the 849 texel corners
// (c853 PS_AverageLum0's tap, then its dp3 in the microcode's order b, r, g), the 853 -> 854 resolve's mean in its
// order (0,0) (0,1) (1,0) (1,1), the 855 tap's corner mean (lerp in x, then y). Fixed 16 taps: bounded.
layout(set = 0, binding = 0) uniform sampler2D src;  // linear, clamp (as HDRSampler)
layout(location = 0) out float o_lum;

float dp(vec3 c) { return c.b * 0.0720999986 + c.r * 0.212500006 + c.g * 0.715399981; }
float l853(ivec2 q, vec2 inv) { return dp(textureLod(src, (vec2(q * 2) + 1.0) * inv, 0.0).rgb); }
float l854(ivec2 s, vec2 inv) {
  const ivec2 b = s * 2;
  return (((l853(b, inv) + l853(b + ivec2(0, 1), inv)) + l853(b + ivec2(1, 0), inv)) + l853(b + ivec2(1, 1), inv)) *
         0.25;
}
float corner(float a00, float a10, float a01, float a11) {
  const float top = a00 + (a10 - a00) * 0.5;
  const float bot = a01 + (a11 - a01) * 0.5;
  return top + (bot - top) * 0.5;
}
void main() {
  const vec2 inv = 1.0 / vec2(textureSize(src, 0));
  const ivec2 b = ivec2(gl_FragCoord.xy) * 2;
  o_lum = corner(l854(b, inv), l854(b + ivec2(1, 0), inv), l854(b + ivec2(0, 1), inv), l854(b + ivec2(1, 1), inv));
}
