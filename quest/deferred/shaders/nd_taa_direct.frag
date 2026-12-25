// TAA DIRECT (quest/deferred/nd_taa_direct_logic.h): the history slot TAA LITE wrote this frame -> the target's rgb
// (the pipeline's colorWriteMask is R|G|B: the scene's alpha stays). The texel at the fragment's own pixel (1:1, as
// the legacy NEAREST blit); the value is re-centred on its UNORM8 code (NdTaaDirectFragValue) so a round-to-nearest
// and a truncating float -> UNORM8 store both write the history's code.
#version 450

layout(set = 0, binding = 0) uniform sampler2D u_hist;

layout(location = 0) out vec4 o_color;

void main() {
  const vec3 c = texelFetch(u_hist, ivec2(gl_FragCoord.xy), 0).rgb;
  o_color = vec4((floor(c * 255.0 + 0.5) + 0.25) / 255.0, 1.0);
}
