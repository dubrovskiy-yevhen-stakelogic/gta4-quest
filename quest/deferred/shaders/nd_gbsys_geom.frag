#version 450
// GB-SYSMEM geom trigger: writes nothing (no outputs; the pipeline's colour write masks are 0 and
// depth / stencil are off as well). Normally it never runs (the triangle of the vertex stage has
// zero area), but exactness does not rely on that.
void main() {
}
