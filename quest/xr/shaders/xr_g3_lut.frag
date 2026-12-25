// The half bit pattern of each channel looks up the byte the XR-1 blit gives for it (RGBA8_UINT 256 x 256, texel
// = pattern, component = channel; built by the calibration, 5.3) and writes (byte + 0.25) / 255, which any sane
// UNORM rounding turns back into exactly `byte`. Push constants as xr_g3_hw.frag (neg 2: the byte one step
// towards 128).
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2D src;
layout(set = 0, binding = 1) uniform utexture2D lut;
layout(push_constant) uniform Push {
  ivec2 shift;
  ivec2 poke;
  int poke_on;
} pc;
layout(location = 0) out vec4 color;
uint Pattern(float v) { return packHalf2x16(vec2(v, 0.0)) & 0xFFFFu; }
uint Byte(uint pattern, int channel) {
  return texelFetch(lut, ivec2(int(pattern & 255u), int(pattern >> 8)), 0)[channel];
}
void main() {
  const ivec2 size = textureSize(src, 0);
  const ivec2 p = ivec2(gl_FragCoord.xy);
  const vec4 v = texelFetch(src, min(p + pc.shift, size - 1), 0);
  uvec4 b = uvec4(Byte(Pattern(v.r), 0), Byte(Pattern(v.g), 1), Byte(Pattern(v.b), 2), Byte(Pattern(v.a), 3));
  if (pc.poke_on != 0 && p == pc.poke) b.r = b.r >= 128u ? b.r - 1u : b.r + 1u;
  color = (vec4(b) + 0.25) / 255.0;
}
