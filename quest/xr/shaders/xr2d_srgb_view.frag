// XR2D, converter 2 "srgb view": the XR-2 swapchain write as a draw. src = an R8G8B8A8_SRGB view of the ring slot
// (MUTABLE ring): texelFetch decodes each byte (RGB sRGB, alpha linear) and the R8G8B8A8_SRGB attachment encodes it
// back, so the stored byte is the ring byte b (proved for all 4 x 256 codes by the launch calibration, through this
// pipeline, these view formats and this attachment format). One fetch per pixel, no position term on the live pipeline
// (push constants all zero on every live buffer).
// kNeg (specialization constant 0; the negative-control pipeline only, built when a neg prop asks for it):
//   src = the UNORM view of the ring slot (the byte b itself), the output is ramp[sigma(b)] per channel, ramp = a
//   256 x 1 image of bytes (i, i, i, i) through its SRGB view, so the stored byte is sigma(b):
//   poke_on 1 (neg 2): at texel `poke`, R one step towards 128 (exactly 1 byte differs per layer);
//   poke_on 2 (neg 7): every channel 127 <-> 128 (the differ count = the count of 127 / 128 bytes in the rect).
// shift (neg 1, both pipelines): read x + shift (clamped to the image).
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(constant_id = 0) const bool kNeg = false;
layout(set = 0, binding = 0) uniform texture2D src;
layout(set = 0, binding = 1) uniform texture2D ramp;
layout(push_constant) uniform Push {
  ivec2 shift;
  ivec2 poke;
  int poke_on;
} pc;
layout(location = 0) out vec4 color;
uint Byte(float x) { return isnan(x) ? 0u : uint(roundEven(clamp(x, 0.0, 1.0) * 255.0)); }
uint Swap(uint b) { return b == 127u ? 128u : (b == 128u ? 127u : b); }
float Ramp(uint b, int c) { return texelFetch(ramp, ivec2(int(b), 0), 0)[c]; }
void main() {
  const ivec2 size = textureSize(src, 0);
  const ivec2 p = ivec2(gl_FragCoord.xy);
  const vec4 v = texelFetch(src, min(p + pc.shift, size - 1), 0);
  if (!kNeg) {
    color = v;
    return;
  }
  uvec4 b = uvec4(Byte(v.r), Byte(v.g), Byte(v.b), Byte(v.a));
  if (pc.poke_on == 1 && p == pc.poke) b.r = b.r >= 128u ? b.r - 1u : b.r + 1u;
  if (pc.poke_on == 2) b = uvec4(Swap(b.r), Swap(b.g), Swap(b.b), Swap(b.a));
  color = vec4(Ramp(b.r, 0), Ramp(b.g, 1), Ramp(b.b, 2), Ramp(b.a, 3));
}
