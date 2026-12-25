// G3 mode 3 "srgb", converter "hw": the byte the XR-1 blit gives is computed here (round-to-nearest-even of clamp(v)
// * 255; a half times 255 is exact in fp32; NaN -> 0) and written as T[c][b] (table row 256, built by the launch
// calibration) so that the SRGB attachment's encode stores exactly b. Push constants (negative controls only, 10.2;
// all zero on every pre-recorded write):
//   shift   neg 1: read x + shift.x (clamped to the image)
//   poke    neg 2: at this texel, the R byte one step towards 128 (the stored byte differs by exactly 1)
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2D src;
layout(set = 0, binding = 1) uniform texture2D table;
layout(push_constant) uniform Push {
  ivec2 shift;
  ivec2 poke;
  int poke_on;
} pc;
layout(location = 0) out vec4 color;
uint Byte(float x) { return isnan(x) ? 0u : uint(roundEven(clamp(x, 0.0, 1.0) * 255.0)); }
vec4 T(uint b) { return texelFetch(table, ivec2(int(b), 256), 0); }
void main() {
  const ivec2 size = textureSize(src, 0);
  const ivec2 p = ivec2(gl_FragCoord.xy);
  const vec4 v = texelFetch(src, min(p + pc.shift, size - 1), 0);
  uvec4 b = uvec4(Byte(v.r), Byte(v.g), Byte(v.b), Byte(v.a));
  if (pc.poke_on != 0 && p == pc.poke) b.r = b.r >= 128u ? b.r - 1u : b.r + 1u;
  color = vec4(T(b.r).r, T(b.g).g, T(b.b).b, T(b.a).a);
}
