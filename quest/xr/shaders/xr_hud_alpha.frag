// VR-HUD2 B: the minimap quad's coverage alpha (xr_hud_presenter.inc HudAlphaPass). Drawn over the 512 x 512 minimap
// image (a full-screen triangle, xr_g3.vert) with blend colour = dst * SRC_ALPHA, alpha = src: the image becomes
// PREMULTIPLIED rgb * coverage with alpha = coverage of the radar circle (antialiased edge of `feather` pixels), so the
// quad is composited with XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT like RDR1's HUD quads (VrHud.cpp:832) and
// whatever alpha the game left in its eye image does not matter.
#version 450
layout(push_constant) uniform Circle {
  vec4 c;  // cx, cy, r, feather (pixels of the target)
} pc;
layout(location = 0) out vec4 o;
void main() {
  const float d = length(gl_FragCoord.xy - pc.c.xy);
  const float cov = clamp((pc.c.z - d) / max(pc.c.w, 0.001) + 0.5, 0.0, 1.0);
  o = vec4(0.0, 0.0, 0.0, cov);
}
