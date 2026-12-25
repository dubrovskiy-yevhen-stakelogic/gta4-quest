#version 450
// GB-SYSMEM geom trigger: a pass-through geometry shader. Its presence in a draw of the render pass
// instance is what moves the Adreno 740 driver (512.837) from HwBinning to Direct (sysmem) for the
// whole pass (bench quest/tools/bench/gbsys_bench variant geom: 4.84 -> 2.45 ms, bit-exact).
// Triangles in, the same triangle out.
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;

in gl_PerVertex {
  vec4 gl_Position;
} gl_in[];

out gl_PerVertex {
  vec4 gl_Position;
};

void main() {
  for (int i = 0; i < 3; ++i) {
    gl_Position = gl_in[i].gl_Position;
    EmitVertex();
  }
  EndPrimitive();
}
