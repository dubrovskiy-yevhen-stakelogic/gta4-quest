#version 450
// Lum native (quest/lum/lum_native.inc): one full-attachment triangle for scopes A and B.
void main() {
  const vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
