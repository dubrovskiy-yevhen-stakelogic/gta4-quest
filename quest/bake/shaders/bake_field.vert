#version 460
// BAKE pilot (quest/bake/bake_field.h): the vertex stage of the field draw - ONE full-screen triangle (vertex 0..2
// -> NDC (-1,-1) (3,-1) (-1,3)); the pipeline's viewport is the whole eye image and its scissor the B scissor cut
// to the carrier's cover (n5_l.inc, as the tile quads). No input, no descriptor, no push constant, no camera
// register (the right eye's camera shift reaches the fragment stage through the push +160 eye vector).
// Build: bash quest/tools/bake/build_bake_shaders.sh -> quest_nd::kBakeFieldVsSpv.
void main() {
  uint v = uint(gl_VertexIndex);
  vec2 p = vec2(float((v << 1u) & 2u), float(v & 2u));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
