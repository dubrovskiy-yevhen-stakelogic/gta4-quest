// The guest texel as is (texelFetch, no filter); the UNORM attachment view does the FP16 -> UNORM8 conversion
// (calibrated against the XR-1 blit, 5.3).
// Push constants: negative controls only (10.2); all zero on every pre-recorded write.
//   shift   neg 1: read x + shift.x (clamped to the image)
//   poke    neg 2: at this texel, channel R one step (1/255) towards the middle of 0..1
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2D src;
layout(push_constant) uniform Push {
  ivec2 shift;
  ivec2 poke;
  int poke_on;
} pc;
layout(location = 0) out vec4 color;
void main() {
  const ivec2 size = textureSize(src, 0);
  const ivec2 p = ivec2(gl_FragCoord.xy);
  vec4 v = texelFetch(src, min(p + pc.shift, size - 1), 0);
  if (pc.poke_on != 0 && p == pc.poke) {
    const float c = clamp(v.r, 0.0, 1.0);
    v.r = c >= 0.5 ? c - 1.0 / 255.0 : c + 1.0 / 255.0;
  }
  color = v;
}
