// TAA DIRECT (quest/deferred/nd_taa_direct_logic.h): one full-target triangle; the scissor (= the LITE rectangle)
// and the stereo layer's window clip bound what is shaded. No inputs, no descriptors, no push.
#version 450

void main() {
  const vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
