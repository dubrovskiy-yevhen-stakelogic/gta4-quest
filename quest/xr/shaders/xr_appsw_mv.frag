// Camera motion vectors + depth of one eye (layer) of the XR_FB_space_warp swapchains, a full-screen triangle
// (xr_g3.vert) over the whole MV image. The CPU reference is AppswMvRef (quest/xr/xr_appsw_logic.h), host-tested
// against a ray-cast oracle:
//   d   = the slot depth (reverse-Z stored depth, far-of-2x2) of this texel and eye
//   cur = (2u - 1, 1 - 2v, d, 1)  (guest NDC, y up; v down the image)
//   prev = (d <= sky_d ? Rsky[eye]: R[eye]) * cur;  delta = cur - prev / prev.w (0 when prev.w <= 1e-6)
//   MV = (delta.x * sx, (mvy < 0 ? delta.y: -delta.y) * sy, depth mode 0 ? -delta.z: delta.z), alpha 0 gl_FragDepth =
//   depth mode 0 ? 1 - d: d
// C6 (RDR1 runtime/SpaceWarpActors.h port): up to 16 actor blocks per eye (actor_n[eye]; 0 = the camera vectors above
// exactly). A non-sky texel inside a block's rect whose toLocal point lies in the block's padded model box takes prev =
// toPrev * cur instead (the first block wins; blocks sorted nearest first). CPU reference: quest_actors::ShaderDelta
// (quest/xr/xr_appsw_actors_logic.h), host-tested against a ray-cast oracle of moving rigid boxes
// (quest/xr/tests/xr_appsw_actors_tests.cpp).
// A cutscene's cast (actor_n.z actors, 0 = none): the point's world position (relative to the left eye) is tested against
// the capsules of the peds' bones; the nearest axis whose capsule holds it carries the point (its row matrix d gives the
// position in the previous frame). A part wins over any box. CPU reference: quest_actors::ShaderCast.
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2DArray slot_depth;
struct Actor {
  mat4 toLocal;  // current guest NDC -> the actor's model space (homogeneous)
  mat4 toPrev;   // current guest NDC -> previous clip (the actor's rigid motion + the previous eye)
  vec4 rect;     // guest NDC x0 y0 x1 y1
  vec4 lo;       // padded model box min (w = rank)
  vec4 hi;       // padded model box max (w = kind)
};
struct CastActor {
  vec4 rect[2];  // per eye: guest NDC x0 y0 x1 y1
  vec4 sphere;   // around all its parts, radius^2
  vec4 range;    // first part, count
};
struct CastPart {
  vec4 a;     // segment start, radius^2
  vec4 b;     // segment end, 1 / length^2
  vec4 d[3];  // rows: the position in the previous frame
};
layout(std140, set = 0, binding = 1) uniform P2 {
  mat4 R[2];
  mat4 Rsky[2];
  vec4 scale[2];  // x = sx, y = sy
  vec4 params;    // x = mvy (-1 / +1), y = depth mode (0 / 2), z = sky_d, w unused
  vec4 actor_n;   // x / y = blocks of eye 0 / 1, z = actors of the cutscene's cast
  Actor actors[32];  // eye * 16 + i
  mat4 toWorld[2];   // current guest NDC -> world relative to the left eye
  mat4 toPrev[2];    // that world -> previous clip
  CastActor cast_a[7];
  CastPart parts[112];
} u;
layout(push_constant) uniform Push {
  int eye;
} pc;
layout(location = 0) out vec4 motion;
void main() {
  const ivec3 size = textureSize(slot_depth, 0);
  const ivec2 p = min(ivec2(gl_FragCoord.xy), size.xy - 1);
  const float d = texelFetch(slot_depth, ivec3(p, pc.eye), 0).r;
  const vec2 uv = (vec2(p) + 0.5) / vec2(size.xy);
  const vec4 cur = vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, d, 1.0);
  const bool sky = d <= u.params.z;
  vec4 prev = (sky ? u.Rsky[pc.eye] : u.R[pc.eye]) * cur;
  if (!sky) {
    int pick = -1;
    vec3 at = vec3(0.0);
    const int cast_n = min(int(u.actor_n.z), 7);
    if (cast_n > 0) {
      const vec4 w = u.toWorld[pc.eye] * cur;
      if (w.w > 1e-9) {
        at = w.xyz / w.w;
        float best = 1e30;
        for (int i = 0; i < cast_n; ++i) {
          const vec4 r = u.cast_a[i].rect[pc.eye];
          if (cur.x < r.x || cur.y < r.y || cur.x > r.z || cur.y > r.w) continue;
          const vec3 s = at - u.cast_a[i].sphere.xyz;
          if (dot(s, s) > u.cast_a[i].sphere.w) continue;
          const int first = int(u.cast_a[i].range.x), end = min(first + int(u.cast_a[i].range.y), 112);
          for (int k = first; k < end; ++k) {
            const vec4 a = u.parts[k].a, b = u.parts[k].b;
            const vec3 ab = b.xyz - a.xyz, ap = at - a.xyz;
            const vec3 q = ap - ab * clamp(dot(ap, ab) * b.w, 0.0, 1.0);
            const float d2 = dot(q, q);
            if (d2 <= a.w && d2 < best) {
              best = d2;
              pick = k;
            }
          }
        }
      }
    }
    if (pick >= 0) {
      const vec4 p1 = vec4(at, 1.0);
      prev = u.toPrev[pc.eye] *
             vec4(dot(u.parts[pick].d[0], p1), dot(u.parts[pick].d[1], p1), dot(u.parts[pick].d[2], p1), 1.0);
    }
    const int n = pick >= 0 ? 0 : min(int(u.actor_n[pc.eye]), 16);
    for (int i = 0; i < n; ++i) {
      const int k = pc.eye * 16 + i;
      const vec4 r = u.actors[k].rect;
      if (cur.x < r.x || cur.y < r.y || cur.x > r.z || cur.y > r.w) continue;
      const vec4 l = u.actors[k].toLocal * cur;
      if (!(l.w > 1e-9)) continue;
      const vec3 q = l.xyz / l.w;
      if (any(lessThan(q, u.actors[k].lo.xyz)) || any(greaterThan(q, u.actors[k].hi.xyz))) continue;
      prev = u.actors[k].toPrev * cur;
      break;
    }
  }
  vec3 delta = vec3(0.0);
  if (prev.w > 1e-6) delta = cur.xyz - prev.xyz / prev.w;
  const vec2 s = u.scale[pc.eye].xy;
  motion = vec4(delta.x * s.x, (u.params.x < 0.0 ? delta.y : -delta.y) * s.y,
                u.params.y > 1.0 ? delta.z : -delta.z, 0.0);
  gl_FragDepth = u.params.y > 1.0 ? d : 1.0 - d;
}
