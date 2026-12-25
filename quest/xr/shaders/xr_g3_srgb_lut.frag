// G3 mode 3 "srgb", converter "lut": the half bit pattern of each channel looks up F[c][h] = T[c][blit[c][h]]
// (RGBA32F, rows 0..255 of the table image: texel = pattern, component = channel; built by the launch calibration),
// the value the SRGB attachment's encode stores as the blit's byte. Push constants as xr_g3_srgb_hw.frag. Neg 2 (one
// texel only): the R byte is found by a binary search of row 256 (T[0][b], strictly increasing; F is an exact copy
// of one of its values), then T[0][b +- 1] is written.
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
uint Pattern(float v) { return packHalf2x16(vec2(v, 0.0)) & 0xFFFFu; }
float F(uint pattern, int channel) {
  return texelFetch(table, ivec2(int(pattern & 255u), int(pattern >> 8)), 0)[channel];
}
float Row(uint b) { return texelFetch(table, ivec2(int(b), 256), 0).r; }
void main() {
  const ivec2 size = textureSize(src, 0);
  const ivec2 p = ivec2(gl_FragCoord.xy);
  const vec4 v = texelFetch(src, min(p + pc.shift, size - 1), 0);
  vec4 o = vec4(F(Pattern(v.r), 0), F(Pattern(v.g), 1), F(Pattern(v.b), 2), F(Pattern(v.a), 3));
  if (pc.poke_on != 0 && p == pc.poke) {
    uint lo = 0u, hi = 255u;
    for (int i = 0; i < 8; ++i) {
      const uint mid = (lo + hi) >> 1;
      if (Row(mid) < o.r) {
        lo = mid + 1u;
      } else {
        hi = mid;
      }
    }
    o.r = Row(lo >= 128u ? lo - 1u : lo + 1u);
  }
  color = o;
}
