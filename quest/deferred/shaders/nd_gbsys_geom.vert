#version 450
// GB-SYSMEM geom trigger (stereo_tape.cpp ndsys): the vertex stage of the one no-op draw recorded at
// the end of the G-buffer eye scope. vkCmdDraw(3, 1, 0, 0) with no vertex input: all three vertices of
// the triangle are the same point inside clip space, so the triangle has zero area (normally no sample
// is covered; the spec does not promise it). Nothing is written either way: the pipeline's colour
// write masks are 0, depth / stencil tests and writes are off, the fragment stage is empty. No push
// constants, no descriptor sets, no inputs.
// (the built-in block redeclared as the geometry stage takes it: gl_Position only)
out gl_PerVertex {
  vec4 gl_Position;
};

void main() {
  gl_Position = vec4(0.0, 0.0, 0.5, 1.0);
}
