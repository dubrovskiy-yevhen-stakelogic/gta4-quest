// WATER SMOOTH (quest/water/water_warp_logic.h SmoothStep): on a frame that refreshed the water reflection (320x180,
// one sample per pixel) out = mix(history turned to this frame's rotation, the raw capture, alpha). The history is the
// previous result; outside its image or not finite: the raw capture. h2.w = 1: the clamped Catmull-Rom of
// water_warp_ps.glsl, else the history's own texel (a head at rest: no resample, no blur).
// Compiled by quest/water/build_water_warp_ps.sh into water_smooth_ps.h (checked in).
#version 450
layout(set = 0, binding = 0) uniform sampler2D u_history;
layout(set = 0, binding = 1) uniform sampler2D u_raw;
layout(push_constant) uniform Push {
  vec4 h0;  // H row 0 (this frame's uv -> the history's), w = 1 / width
  vec4 h1;  // H row 1, w = 1 / height
  vec4 h2;  // H row 2, w = 1: resample
  vec4 k;   // x = alpha, the raw capture's share
} pc;
layout(location = 0) out vec4 o_color;
vec4 CrW(float t) {
  float t2 = t * t, t3 = t2 * t;
  return vec4(-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1.0, -1.5 * t3 + 2.0 * t2 + 0.5 * t, 0.5 * t3 - 0.5 * t2);
}
vec4 Cubic(vec2 s) {
  ivec2 size = textureSize(u_history, 0);
  vec2 f = s * vec2(size) - 0.5;
  vec2 b = floor(f);
  vec2 a = f - b;
  ivec2 i0 = ivec2(b);
  vec4 wx = CrW(a.x), wy = CrW(a.y);
  vec4 sum = vec4(0.0), lo = vec4(1e30), hi = vec4(-1e30);
  for (int j = 0; j < 4; ++j) {
    int y = clamp(i0.y + j - 1, 0, size.y - 1);
    vec4 row = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
      int x = clamp(i0.x + i - 1, 0, size.x - 1);
      vec4 t = texelFetch(u_history, ivec2(x, y), 0);
      row += wx[i] * t;
      if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
        lo = min(lo, t);
        hi = max(hi, t);
      }
    }
    sum += wy[j] * row;
  }
  return clamp(sum, lo, hi);
}
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  vec4 raw = texelFetch(u_raw, at, 0);
  vec4 history = raw;
  if (pc.h2.w > 0.5) {
    vec3 p = vec3(gl_FragCoord.x * pc.h0.w, gl_FragCoord.y * pc.h1.w, 1.0);
    vec3 q = vec3(dot(pc.h0.xyz, p), dot(pc.h1.xyz, p), dot(pc.h2.xyz, p));
    vec2 s = q.z > 1e-6 ? q.xy / q.z : vec2(-1.0);
    if (all(greaterThanEqual(s, vec2(0.0))) && all(lessThanEqual(s, vec2(1.0)))) history = Cubic(s);
  } else {
    history = texelFetch(u_history, at, 0);
  }
  vec4 o = mix(history, raw, pc.k.x);
  o_color = any(isnan(o)) || any(isinf(o)) ? raw : o;
}
