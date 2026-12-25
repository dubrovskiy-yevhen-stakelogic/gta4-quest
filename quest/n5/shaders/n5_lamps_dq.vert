#version 460
// N5 D: the vertex stage of B's tile quads (n5_lamps_dq.frag; n5_l.inc N5AtHead: vkCmdDraw(6, quads)). Instance i =
// one listed (non-empty) 32 px tile of the quad block (set 2 binding 0, n5_list.h kN5DQuadBytes: the tile index u16 at
// vec4 8 + i / 8), vertex 0..5 = the corners (0,0) (1,0) (0,1) / (1,0) (1,1) (0,1) of [tx 32, min((tx + 1) 32, W)) x
// (y alike) -> NDC = px (2 / W) - 1 (the pipeline's viewport is the whole eye image, 0, 0, W, H). An instance past the
// count or a tile off the grid collapses to a point (nothing rasterised). Reads no push constant and no camera
// register: the stereo patch (quest/stereo/stereo_spirv.h PatchVertexEyeMatrix) leaves it as it leaves vs0 (kNoCamera)
// - both eyes rasterise the same tiles (the list's tiles are the union of both eyes' footprints in one pixel grid, as
// the S2 module reads them). No outputs but gl_Position. Host twin: n5_list.h N5DQuadCorner.
// Build: bash quest/tools/n5/build_n5_shaders.sh -> quest_nd::kN5LampsDQVsSpv (spirv-opt -O, entry main).
layout(set = 2, binding = 0, std140) uniform N5Quads { uvec4 q[288]; } n5q;

void main() {
  uint inst = uint(gl_InstanceIndex), c = uint(gl_VertexIndex) % 6u;
  uvec4 h = n5q.q[5];  // (tiles_x, quad count, W, H)
  vec4 s = uintBitsToFloat(n5q.q[4]);
  uint tiles_y = (h.w + 31u) >> 5u;
  uint tile = 0xFFFFFFFFu;
  if (inst < min(h.y, 2240u) && h.x != 0u) tile = (n5q.q[8u + (inst >> 3u)][(inst >> 1u) & 3u] >> (16u * (inst & 1u))) & 0xFFFFu;
  if (h.x == 0u || tile >= h.x * tiles_y) {
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  uint cx = (c == 1u || c == 3u || c == 4u) ? 1u : 0u;
  uint cy = (c == 2u || c == 4u || c == 5u) ? 1u : 0u;
  uint px = min((tile % h.x + cx) << 5u, h.z);
  uint py = min((tile / h.x + cy) << 5u, h.w);
  precise float ax = float(px) * s.x;
  precise float ay = float(py) * s.y;
  precise float nx = ax - 1.0;
  precise float ny = ay - 1.0;
  gl_Position = vec4(nx, ny, 0.0, 1.0);
}
