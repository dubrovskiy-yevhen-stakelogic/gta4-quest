// Transliteration of the deferred-lighting pixel shaders ps0 / ps4 / ps5 / ps6 / ps9 / ps14
// and of the local contribution VS outputs (vs3 / vs6), reusable by R5 (P-L1) in a fragment
// shader; the global families ps1 / ps2 / ps3 are generated (nd_light_globals.glsl, included
// at the end).
//
// Source of truth: the *_final.spv modules as the game runs them (R0 dumps, decoded with
// spirv-cross into). Every floating-point operation below is the same SPIR-V operation on the
// same operands as in that module (OpFMul / OpFAdd kept separate, no dot(), three-term sums
// in the module's ((x + y) + z) register order, the legacy-multiply guard `lmul` exactly
// where the final module keeps it). Independent computations are regrouped (the depth fetch
// and the attenuation first) - that changes no result: each value has the same expression
// tree. Comments name the decoded SSA ids (ps6: _N of deferred_lighting_ps6_*_final.glsl,
// ...).
//
// No `precise` in pixel-shader code (the final modules carry no NoContraction), unless the
// includer defines ND_PRECISE as `precise` (the second compute variant, amendment C2,
// which tells whether the device fuses multiply-adds differently in compute and fragment).
//
// Conventions fixed from the final SPIR-V:
//  * fragment position: pix = (gl_FragCoord.xy - 0.5) * fragScale (shared +744); the caller
//    passes fcm = gl_FragCoord.xy - 0.5 (compute: vec2(gid), exact) and ff = +-1
//    (gl_FrontFacing; it only flips the sign inside abs());
//  * uv = (abs(pix) + 0.51) * cScreen.zw, cScreen = PS c208 (ps4/5/6/9) / c212 (ps14);
//  * camera: c15e = c15 + c12 * eye (PS push +160; left eye 0);
//  * v0 from the VS: (c15e - Pw, clip.w); the validator passes (ray, 1) (nd_raymap.h);
//  * half-pixel: see nd_raymap.h (VS adds shared +552 * w, then negates y);
//  * epilogue: colour output scale / NaN -> 0 / clamp (shared +864 / +880 / +896); for the
//    HDR targets only alpha has min <= max (7e3), RGB is passed through scaled.
//
// The includer defines, before including this file:
//   vec4  ndPsC(uint reg);                         PS constant register (host-order vec4)
//   vec4  ndVsC(uint reg);                         VS constant register
//   uint  ndSharedU(uint byte_offset);             NativeSharedConstants word
//   float ndLodBias(uint stage);                   shared sampler_lod_bias[stage]
//   vec4  ndTex(uint stage, vec2 uv);              == texture(s[stage], uv, ndLodBias(stage))
//   vec4  ndTexLod(uint stage, vec2 uv, float lod) == textureLod(s[stage], uv, lod)
//   vec3  ndBr3(vec3 p);                           world-position bracket (identity normally)
// and requires GL_EXT_spirv_intrinsics (NMax).
#ifndef ND_LIGHT_GLSL
#define ND_LIGHT_GLSL

#ifndef ND_PRECISE
#define ND_PRECISE
#endif

#define ND_FLT_MAX 3.4028234663852885981170418348452e+38

spirv_instruction(set = "GLSL.std.450", id = 80) float ndNMax(float, float);
spirv_instruction(set = "GLSL.std.450", id = 80) vec2 ndNMax(vec2, vec2);
spirv_instruction(set = "GLSL.std.450", id = 80) vec3 ndNMax(vec3, vec3);
spirv_instruction(set = "GLSL.std.450", id = 80) vec4 ndNMax(vec4, vec4);
// NMin: the global families ps1 / ps3 (nd_light_globals.glsl).
spirv_instruction(set = "GLSL.std.450", id = 79) float ndNMin(float, float);
spirv_instruction(set = "GLSL.std.450", id = 79) vec2 ndNMin(vec2, vec2);
spirv_instruction(set = "GLSL.std.450", id = 79) vec3 ndNMin(vec3, vec3);
spirv_instruction(set = "GLSL.std.450", id = 79) vec4 ndNMin(vec4, vec4);

// Legacy multiply guard (Xenos mul: 0 * x = 0): a's exponent field 0 (zero or denormal)
// -> +0, else a * K. The final modules test the exponent of a (or of -a: same bits).
// Same instruction pattern as the final modules (bitcast select of the product), so the
// driver treats the product the same way (no fusion through the select).
float lmul(float a, float K) {
  ND_PRECISE float p = a * K;
  return uintBitsToFloat(mix(floatBitsToUint(p), 0u, (floatBitsToUint(a) & 0x7F800000u) == 0u));
}
vec2 lmul2(vec2 a, vec2 K) { return vec2(lmul(a.x, K.x), lmul(a.y, K.y)); }
vec3 lmul3(vec3 a, vec3 K) { return vec3(lmul(a.x, K.x), lmul(a.y, K.y), lmul(a.z, K.z)); }
vec4 lmul4(vec4 a, vec4 K) { return vec4(lmul(a.x, K.x), lmul(a.y, K.y), lmul(a.z, K.z), lmul(a.w, K.w)); }
float CL(float x) { return clamp(x, -ND_FLT_MAX, ND_FLT_MAX); }
float sat(float x) { return clamp(x, 0.0, 1.0); }
vec2 sat2(vec2 x) { return clamp(x, vec2(0.0), vec2(1.0)); }
// ((x + y) + z) of a three-component vector, the modules' register order.
float sum3(vec3 v) {
  ND_PRECISE float s = (v.x + v.y) + v.z;
  return s;
}

// ---------------------------------------------------------------------------------------
// G-buffer decodes (shared with the mode-3 selftest and mirrored in tests/nd_light_ref.h).

// RT1 (normal) of ps5 / ps6: 8-bit high bytes in xyz plus 2 + 3 + 3 low bits packed in w.
// Returns the vector before normalize (after the -128).
vec3 ndDecodeRt1Ps6(vec4 t1) {
  ND_PRECISE vec3 wk = lmul3(t1.www, vec3(0.99609375, 7.96875, 63.75));    // _325
  ND_PRECISE vec3 fr = fract(wk);                                          // _331
  ND_PRECISE vec3 fr2 = fr.zxy + fr.zxy;                                   // _350 -> _161.yzw
  ND_PRECISE float t1z256 = t1.z * 256.0;                                  // _372
  ND_PRECISE float nx = t1z256 + fr2.x;                                    // _163.x
  ND_PRECISE vec2 low = lmul2(vec2(fr.y, fr.z), vec2(-0.25)) + vec2(fr2.y, fr2.z);  // _467.yz
  ND_PRECISE vec2 nyz = lmul2(t1.xy, vec2(256.0)) + low;                   // _493
  ND_PRECISE vec3 n0 = vec3(nx, nyz.x, nyz.y) + vec3(-128.0);              // _584
  return n0;
}

// RT1 of ps4 (same bits as ps6 in value; literal form kept).
vec3 ndDecodeRt1Ps4(vec4 t1) {
  ND_PRECISE vec3 hi = lmul3(t1.zxy, vec3(256.0));                         // _299 -> _164
  ND_PRECISE vec3 wk = lmul3(t1.www, vec3(0.99609375, 7.96875, 63.75));    // _333
  ND_PRECISE vec3 fr = fract(wk);                                          // _339 -> _165.yzw
  ND_PRECISE float frz2 = fr.z * 2.0;                                      // _374
  ND_PRECISE float nx = frz2 + hi.x;                                       // _164.x
  ND_PRECISE vec2 q = lmul2(vec2(fr.y, fr.z), vec2(0.25));                 // _632.yz
  ND_PRECISE vec2 p = lmul2(vec2(fr.x, fr.y), vec2(2.0)) + (-q);           // _646
  ND_PRECISE vec2 nyz = p + hi.yz;                                         // _652
  ND_PRECISE vec3 n0 = vec3(nx, nyz.x, nyz.y) + vec3(-128.0);              // _655
  return n0;
}

// RT1 of ps0 (different association). Returns (x, y, z) = (_630.w, _630.y, _630.z):
// x = 256 t.z + 2 fr63, y = 2 fr256 + (-0.25 fr32 + 256 t.x), z = 2 fr32 + (-0.25 fr63 + 256 t.y).
vec3 ndDecodeRt1Ps0(vec4 t1) {
  ND_PRECISE vec3 wk = lmul3(t1.www, vec3(63.75, 0.99609375, 7.96875));    // _324 (k63, k256, k32)
  ND_PRECISE vec3 fr = fract(wk);                                          // _448.yzw
  ND_PRECISE float hx = 256.0 * ndNMax(t1.x, t1.x);                        // _342 (_218.w = NMax(_220.y))
  ND_PRECISE float hy = 256.0 * t1.y;                                      // _414
  ND_PRECISE float hz = 256.0 * t1.z;                                      // _475
  ND_PRECISE float f63x2 = fr.x * 2.0;                                     // _505
  ND_PRECISE float nx = f63x2 + hz;                                        // _220.w
  ND_PRECISE vec2 a = lmul2(vec2(fr.z, fr.x), vec2(-0.25)) + vec2(hx, hy); // _546
  ND_PRECISE vec2 b = lmul2(vec2(fr.y, fr.z), vec2(2.0)) + a;              // _560
  ND_PRECISE vec3 n0 = vec3(nx, b.x, b.y) + vec3(-128.0);                  // _630.wyz
  return n0;
}

// RT1 of ps9: 8-bit, xyz.
vec3 ndDecodeRt1Ps9(vec4 t1) {
  ND_PRECISE vec3 n0 = lmul3(t1.xyz, vec3(2.0)) + vec3(-1.0);              // _269
  return n0;
}

// RT1 of ps14: 8-bit, returned in the module's zxy order (_347 = f(t.zxy)).
vec3 ndDecodeRt1Ps14(vec4 t1) {
  ND_PRECISE vec3 n0 = lmul3(t1.zxy, vec3(2.0)) + vec3(-1.0);              // _347
  return n0;
}

// Stencil byte as the shaders see it: 255 * (806 alias).z; bit 7 gate; low 7 bits.
// out: x = gate (st >= 128), y = ps6 pass (7.9 > low7), z = ps5 / ps9 pass (low7 >= 7.9),
// w = ps0 tree (0.1 > |st - 3|).
vec4 ndStencilGates(float tst) {
  ND_PRECISE float st = 255.0 * tst;                                       // _411
  float gate = float(st >= 128.0);                                         // _164.w
  ND_PRECISE float low7 = lmul(gate, -128.0) + st;                         // _467.x
  ND_PRECISE float st3 = st + (-3.0);                                      // ps0 _630.x
  return vec4(gate, float(7.9 > low7), float(low7 >= 7.9), float(0.1 > abs(st3)));
}

// ---------------------------------------------------------------------------------------
// Local light: VS-derived varyings (vs3 b = 208, vs6 b = 215; nd_light_families.h).
struct NdLocalVaryings { vec4 v0, v1, v2, v3, v4; };

NdLocalVaryings ndLocalVaryings(uint b, vec3 ray) {
  NdLocalVaryings V;
  V.v0 = vec4(ray, 1.0);
  V.v1 = vec4(ndVsC(b).x, ndVsC(b + 5u).x, ndVsC(b + 9u).x, ndVsC(b + 10u).x);
  vec3 pos = ndVsC(b + 1u).xyz;
  V.v2 = vec4(ndNMax(vec4(pos, 0.0), vec4(pos, 0.0)).xyz, 0.0);
  V.v3 = vec4(lmul3(ndVsC(b + 2u).xyz, vec3(-1.0)), 0.0);
  vec4 col = ndVsC(b + 11u);
  ND_PRECISE vec3 c4 = col.xyz * col.www;                                       // _890
  V.v4 = vec4(c4, 0.0);
  return V;
}

// Fragment inputs common to every family.
struct NdFrag {
  vec2 fcm;   // gl_FragCoord.xy - 0.5
  float ff;   // gl_FrontFacing ? 1 : -1
  vec4 eye;   // PS push +160 (camera shift k); left eye 0
};

vec2 ndFragScale() {
  return uintBitsToFloat(uvec2(ndSharedU(kNdSharedFragScale), ndSharedU(kNdSharedFragScale + 4u)));
}

// Prefix shared by the local families up to the attenuation: uv, depth -> linear depth,
// world position P, L = v2 - P, |L|^2 and (sat(1 - |L|^2 invSqrR))^2^2.
struct NdLocalPre {
  vec2 uv;
  float rcp;   // CL(1 / (v0.w * lin))
  vec3 Vr;     // rcp * v0.xyz
  vec3 P;      // c15e + Vr  (bracketed)
  vec3 Lv;     // (-P) + v2
  float d2;    // (L.z^2 + L.x^2) + L.y^2
  float a1;    // a0 * a0
  float att;   // a1 * a1
};

// screen_reg: c208 (ps4/5/6/9) / c212 (ps14); proj_reg: c209 / c213; depth_stage: 4 / 2 (ps9) / 5 (ps14).
NdLocalPre ndLocalPrefix(NdFrag F, NdLocalVaryings V, uint screen_reg, uint proj_reg, uint depth_stage) {
  NdLocalPre R;
  ND_PRECISE vec2 pix = F.fcm * ndFragScale();                                   // _180
  ND_PRECISE vec2 uvb = abs(pix * vec2(F.ff, 1.0)) + vec2(0.5099999904632568359375);
  ND_PRECISE vec2 uv = uvb * ndPsC(screen_reg).zw;                                // _211
  R.uv = uv;
  float tz = ndTex(depth_stage, uv).x;                                            // _159.w
  vec4 cproj = ndPsC(proj_reg);
  ND_PRECISE float lin0 = tz * cproj.z;                                           // _311
  ND_PRECISE float lin = lin0 + cproj.w;                                          // _159.w
  ND_PRECISE float wl = V.v0.w * ndNMax(lin, lin);                                // _348
  ND_PRECISE float rcp = CL(1.0 / wl);                                            // _159.w
  R.rcp = rcp;
  ND_PRECISE vec3 Vr = vec3(rcp) * V.v0.xyz;                                      // _393 (permuted)
  R.Vr = Vr;
  ND_PRECISE vec4 c15e = ndPsC(15u) + (ndPsC(12u) * F.eye);
  ND_PRECISE vec3 P0 = Vr + c15e.xyz;                                             // _160.xyz
  vec3 P = ndBr3(P0);
  R.P = P;
  ND_PRECISE vec3 Lv = (-P) + V.v2.xyz;                                           // _500
  R.Lv = Lv;
  ND_PRECISE vec3 Lz = Lv.zxy;
  ND_PRECISE vec3 Lsq = Lz * Lz;                                                  // _535
  ND_PRECISE float d2 = sum3(Lsq);                                                // _157.z
  R.d2 = d2;
  ND_PRECISE float f0 = (-d2) * V.v1.y;                                           // _578
  ND_PRECISE float a0 = sat(f0 + 1.0);                                            // _157.x
  ND_PRECISE float a1 = a0 * a0;                                                  // _660
  ND_PRECISE float att = a1 * a1;                                                 // _700
  R.a1 = a1;
  R.att = att;
  return R;
}

// |Vr|^2 as ((z^2 + x^2) + y^2), the order every local module uses (ps6 _429 on _393 = Vr.zxy).
float ndVlen2(vec3 Vr) {
  ND_PRECISE vec3 q = Vr.zxy * Vr.zxy;
  ND_PRECISE float s = sum3(q);
  return s;
}

// Shared by every family: the specular exponent of the last evaluation (gloss buckets)
// and whether the attenuation early-out was taken.
float g_ndGloss = 0.0;
bool g_ndEarly = false;

// ---------------------------------------------------------------------------------------
// ps6 (main local family; material low7 <= 7).
vec4 ndPs6(NdFrag F, NdLocalVaryings V, bool early, bool need_alpha) {
  NdLocalPre R = ndLocalPrefix(F, V, 208u, 209u, 4u);
  ND_PRECISE vec2 tail = sat2(vec2(0.0, R.att) + vec2(0.5, -0.100000001490116119384765625));
  ND_PRECISE float attF = tail.y;                                                 // _790.y
  g_ndEarly = false;
  g_ndGloss = 0.0;
  if (early && attF == 0.0) {
    g_ndEarly = true;
    float alpha = 0.0;
    if (need_alpha) {
      vec4 t2e = ndTex(2u, R.uv);
      vec4 gates = ndStencilGates(ndTex(5u, R.uv).z);
      ND_PRECISE float t2z2e = t2e.z * t2e.z;                                     // _602
      ND_PRECISE float k = sat(t2z2e + 0.5);                                      // _790.x
      ND_PRECISE float a = gates.y * ndNMax(k, k);                                // _999
      alpha = a;
    }
    return vec4(0.0, 0.0, 0.0, alpha);
  }
  vec4 t1 = ndTex(1u, R.uv);                                                      // _241
  vec4 t2 = ndTex(2u, R.uv);                                                      // _274
  vec4 gates = ndStencilGates(ndTex(5u, R.uv).z);                                 // _158.x -> _157.w
  float stGate = gates.y;
  vec3 N0 = ndDecodeRt1Ps6(t1);                                                   // _584
  ND_PRECISE float vlen2 = ndVlen2(R.Vr);                                         // _159.w
  ND_PRECISE float vinv = CL(inversesqrt(abs(vlen2)));                            // _159.x
  ND_PRECISE vec3 Vn = R.Vr * vec3(vinv);                                         // _523 (_157.yzx = Vr)
  ND_PRECISE float g2 = t2.y * t2.y;                                              // _560
  ND_PRECISE float lenInvL = CL(inversesqrt(abs(R.d2)));                          // _157.z
  ND_PRECISE vec3 Ln = R.Lv * vec3(lenInvL);                                      // _643
  ND_PRECISE float t2z2 = t2.z * t2.z;                                            // _602
  ND_PRECISE vec3 N0sq = N0 * N0;                                                 // _614
  ND_PRECISE float nlen2 = sum3(N0sq);                                            // _157.y
  ND_PRECISE vec3 sq3 = Ln.zxy * V.v3.zxy;                                        // _676
  ND_PRECISE float sdot0 = sum3(sq3);                                             // _157.x
  ND_PRECISE float sdot = sdot0 + (-V.v1.z);                                      // _157.x += -_158.z
  ND_PRECISE float ninv = CL(inversesqrt(abs(nlen2)));                            // _157.y
  ND_PRECISE vec3 N = N0 * vec3(ninv);                                            // _722
  ND_PRECISE float sdotN = ndNMax(sdot, sdot);                                    // _725
  ND_PRECISE vec3 vn3 = Vn.zxy * N;                                               // _730
  ND_PRECISE float VdN = sum3(vn3);                                               // _162.w
  ND_PRECISE float spot0 = V.v1.w * sdotN;                                        // _755
  ND_PRECISE float spot = sat(spot0);                                             // _159.w
  ND_PRECISE vec3 nl3 = Ln.zxy * N;                                               // _768
  ND_PRECISE float NdL = sat(sum3(nl3));                                          // _158.x
  ND_PRECISE float t2x2 = t2.x + t2.x;                                            // _158.w
  ND_PRECISE vec2 tail2 = sat2(vec2(t2z2, R.att) + vec2(0.5, -0.100000001490116119384765625));  // _790
  ND_PRECISE float VdN2 = VdN + VdN;                                              // _157.x
  ND_PRECISE vec3 r811 = (-N) * vec3(VdN2);                                       // _811
  ND_PRECISE vec3 r823 = Ln.zxy * (r811 + Vn.zxy);                                // _823
  ND_PRECISE float LR = sat(sum3(r823));                                          // _157.x
  ND_PRECISE float logLR = CL(log2(LR));                                          // _157.x
  ND_PRECISE vec2 gk = lmul2(vec2(g2, spot), vec2(512.0, 1.111111164093017578125));
  g_ndGloss = gk.x;
  ND_PRECISE vec2 r864 = gk * vec2(logLR, tail2.y);                               // _864
  ND_PRECISE vec3 colF = vec3(r864.y) * V.v4.xyz;                                 // _870
  ND_PRECISE float specP = exp2(r864.x);                                          // _158.y
  ND_PRECISE vec3 spec = colF * vec3(specP);                                      // _900
  ND_PRECISE vec3 diff = colF * vec3(NdL);                                        // _912
  vec3 alb = ndTex(0u, R.uv).xyz;
  ND_PRECISE vec3 diffA = diff * alb;                                             // _928
  ND_PRECISE vec3 specS = spec * vec3(t2x2);                                      // _944
  ND_PRECISE vec3 c0 = (specS + diffA) * vec3(stGate);                            // _962
  ND_PRECISE vec3 rgb = c0 * vec3(tail2.x);                                       // _982
  ND_PRECISE float alpha = stGate * ndNMax(tail2.x, tail2.x);                     // _999
  return vec4(rgb, alpha);
}

// ---------------------------------------------------------------------------------------
// ps5 (material low7 >= 8): like ps6 with its own association and alpha = stencil pass.
vec4 ndPs5(NdFrag F, NdLocalVaryings V, bool early, bool need_alpha) {
  NdLocalPre R = ndLocalPrefix(F, V, 208u, 209u, 4u);
  ND_PRECISE float attF = sat((-0.100000001490116119384765625) - (-R.att));     // _157.y
  g_ndEarly = false;
  g_ndGloss = 0.0;
  if (early && attF == 0.0) {
    g_ndEarly = true;
    float alpha = 0.0;
    if (need_alpha) alpha = ndStencilGates(ndTex(5u, R.uv).z).z;                 // _159.w
    return vec4(0.0, 0.0, 0.0, alpha);
  }
  vec4 alb4 = ndTex(0u, R.uv);                                                    // _227
  vec4 t2 = ndTex(2u, R.uv);                                                      // _243
  vec4 t1 = ndTex(1u, R.uv);                                                      // _259
  float stGate = ndStencilGates(ndTex(5u, R.uv).z).z;                             // _159.w
  vec3 N0 = ndDecodeRt1Ps6(t1);                                                   // _546
  ND_PRECISE float vlen2 = ndVlen2(R.Vr);                                         // _156.w
  ND_PRECISE float vinv = CL(inversesqrt(abs(vlen2)));
  ND_PRECISE vec3 Vn = R.Vr * vec3(vinv);                                         // _524
  ND_PRECISE vec3 N0sq = N0 * N0;                                                 // _580
  ND_PRECISE float nlen2 = sum3(N0sq);                                            // _156.y
  ND_PRECISE float lenInvL = CL(inversesqrt(abs(R.d2)));                          // _156.x
  ND_PRECISE vec3 Ln = R.Lv * vec3(lenInvL);                                      // _609
  ND_PRECISE vec3 sq3 = Ln.zxy * V.v3.zxy;                                        // _626
  ND_PRECISE float sdot0 = sum3(sq3);
  ND_PRECISE float sdot = sdot0 + (-V.v1.z);                                      // _156.x
  ND_PRECISE float ninv = CL(inversesqrt(abs(nlen2)));                            // _156.y
  ND_PRECISE vec3 N = N0 * vec3(ninv);                                            // _672
  ND_PRECISE vec3 vn3 = Vn.zxy * N;                                               // _691
  ND_PRECISE float VdN = sum3(vn3);                                               // _161.z
  ND_PRECISE float spot0 = V.v1.w * ndNMax(sdot, sdot);                           // _716
  ND_PRECISE float spot = sat(spot0);                                             // _156.z
  ND_PRECISE vec3 nl3 = Ln.zxy * N;                                               // _723
  ND_PRECISE float NdL = sat(sum3(nl3));                                          // _157.w
  ND_PRECISE float t2x2 = t2.x + t2.x;                                            // _156.w
  ND_PRECISE vec2 r748 = vec2(R.a1, t2.y) * vec2(R.a1, t2.y);                     // _748 = (att, g2)
  ND_PRECISE float VdN2 = VdN + VdN;                                              // _157.x
  ND_PRECISE vec3 r754 = -N;
  ND_PRECISE vec3 r759 = r754 * vec3(VdN2);
  ND_PRECISE vec3 r771 = r759 + Vn.zxy;                                           // _771
  ND_PRECISE vec3 r783 = Ln.zxy * r771;
  ND_PRECISE float LR = sat(sum3(r783));                                          // _157.x
  ND_PRECISE float attF2 = sat((-0.100000001490116119384765625) - (-r748.x));     // _157.y
  ND_PRECISE float logLR = CL(log2(LR));
  ND_PRECISE vec2 gk = lmul2(vec2(r748.y, spot), vec2(512.0, 1.111111164093017578125));
  g_ndGloss = gk.x;
  ND_PRECISE vec2 r830 = gk * vec2(logLR, attF2);                                 // _830
  ND_PRECISE vec3 colF = vec3(r830.y) * V.v4.xyz;                                 // _847
  ND_PRECISE float specP = exp2(r830.x);                                          // _157.x
  ND_PRECISE vec3 spec = colF * vec3(specP);                                      // _866
  ND_PRECISE vec3 diff = colF * vec3(NdL);                                        // _878
  ND_PRECISE vec3 diffA = diff * alb4.xyz;                                        // _895
  ND_PRECISE vec3 specS = spec * vec3(t2x2);                                      // _911
  ND_PRECISE vec3 c0 = specS + diffA;                                             // _913
  ND_PRECISE vec3 rgb = c0 * vec3(stGate);                                        // _930
  return ndNMax(vec4(rgb, stGate), vec4(rgb, stGate));                            // _144
}

// ---------------------------------------------------------------------------------------
// ps4 (no stencil gate).
vec4 ndPs4(NdFrag F, NdLocalVaryings V, bool early, bool need_alpha) {
  NdLocalPre R = ndLocalPrefix(F, V, 208u, 209u, 4u);
  ND_PRECISE float attF = sat(R.att + (-0.100000001490116119384765625));          // _159.x
  g_ndEarly = false;
  g_ndGloss = 0.0;
  if (early && attF == 0.0) {
    g_ndEarly = true;
    float alpha = 0.0;
    if (need_alpha) {
      vec4 t2e = ndTex(2u, R.uv);
      ND_PRECISE vec2 q = t2e.yz * t2e.yz;                                        // _287
      ND_PRECISE float a = sat(q.y + 0.5);                                        // _157.w
      alpha = ndNMax(a, a);
    }
    return vec4(0.0, 0.0, 0.0, alpha);
  }
  vec4 alb4 = ndTex(0u, R.uv);                                                    // _227
  vec4 t1 = ndTex(1u, R.uv);                                                      // _260
  vec4 t2 = ndTex(2u, R.uv);                                                      // _275
  ND_PRECISE vec2 r287 = t2.yz * t2.yz;                                           // _287 = (g2, t2z2)
  vec3 N0 = ndDecodeRt1Ps4(t1);                                                   // _655
  ND_PRECISE float g512 = r287.x * 512.0;                                         // _395 (plain)
  g_ndGloss = g512;
  ND_PRECISE float vlen2 = ndVlen2(R.Vr);                                         // _157.y
  ND_PRECISE float vinv = CL(inversesqrt(abs(vlen2)));
  ND_PRECISE vec3 Vn = R.Vr * vec3(vinv);                                         // _491
  ND_PRECISE float lenInvL = CL(inversesqrt(abs(R.d2)));                          // _157.y
  ND_PRECISE vec3 Ln = R.Lv * vec3(lenInvL);                                      // _534
  ND_PRECISE vec3 sq3 = Ln.zxy * V.v3.zxy;                                        // _588
  ND_PRECISE float sdot0 = sum3(sq3);
  ND_PRECISE float sdot = sdot0 + (-V.v1.z);
  ND_PRECISE float spot0 = sdot * V.v1.w;                                         // _618
  ND_PRECISE float spot = sat(spot0);                                             // _165.x
  ND_PRECISE float spotK = lmul(spot, 1.111111164093017578125);                   // _632.x
  ND_PRECISE vec3 N0sq = N0 * N0;                                                 // _670
  ND_PRECISE float nlen2 = sum3(N0sq);
  ND_PRECISE float sa = attF * ndNMax(spotK, spotK);                              // _693
  ND_PRECISE vec3 colF = vec3(sa) * V.v4.xyz;                                     // _711
  ND_PRECISE float ninv = CL(inversesqrt(abs(nlen2)));
  ND_PRECISE vec3 N = N0 * vec3(ninv);                                            // _733
  ND_PRECISE vec3 nl3 = Ln.zxy * N;                                               // _744
  ND_PRECISE float NdL = sat(sum3(nl3));                                          // _157.z
  ND_PRECISE vec3 vn3 = Vn.zxy * N;                                               // _765
  ND_PRECISE float VdN = sum3(vn3);                                               // _163.w
  ND_PRECISE vec2 r777 = vec2(t2.x, VdN) + vec2(t2.x, VdN);                       // _777 = (t2x2, VdN2)
  ND_PRECISE vec3 r795 = (-N) * vec3(r777.y);
  ND_PRECISE vec3 r807 = Ln.zxy * (r795 + Vn.zxy);
  ND_PRECISE float LR = sat(sum3(r807));                                          // _157.y
  ND_PRECISE vec3 diff = colF * vec3(NdL);                                        // _833
  ND_PRECISE float logLR = CL(log2(LR));                                          // _161.w
  ND_PRECISE vec4 r853 = vec4(diff, g512) * vec4(alb4.xyz, logLR);                // _853
  ND_PRECISE float aw = sat(r287.y + 0.5);                                        // _157.w
  ND_PRECISE float specP = exp2(r853.w);                                          // _157.y
  ND_PRECISE vec3 spec = colF * vec3(specP);                                      // _873
  ND_PRECISE vec3 specS = spec * vec3(r777.x);                                    // _879
  ND_PRECISE vec3 rgb = (specS + r853.xyz) * vec3(aw);                            // _908
  return ndNMax(vec4(rgb, aw), vec4(rgb, aw));                                    // _145
}

// ---------------------------------------------------------------------------------------
// ps9 (diffuse with wrap; material low7 >= 8). Stages: 0 albedo, 1 RT1, 2 depth, 4 stencil.
vec4 ndPs9(NdFrag F, NdLocalVaryings V, bool early, bool need_alpha) {
  NdLocalPre R = ndLocalPrefix(F, V, 208u, 209u, 2u);
  ND_PRECISE float attF = sat(R.a1 + (-0.3333333432674407958984375));            // _141.w
  g_ndEarly = false;
  g_ndGloss = 0.0;
  float tst = ndTex(4u, R.uv).z;                                                  // _142.x
  vec4 gs = ndStencilGates(tst);                                                  // _146.x = gs.x
  ND_PRECISE float st = 255.0 * tst;                                              // _327
  ND_PRECISE float g128 = lmul(gs.x, 128.0);                                      // _578.x
  ND_PRECISE float low7 = (-g128) + ndNMax(st, st);                               // _141.y
  float stGate = float(low7 >= 7.900000095367431640625);                          // _141.w
  if (early && attF == 0.0) {
    g_ndEarly = true;
    return vec4(0.0, 0.0, 0.0, need_alpha ? stGate : 0.0);
  }
  vec4 t1 = ndTex(1u, R.uv);                                                      // _257
  vec3 N0 = ndDecodeRt1Ps9(t1);                                                   // _269
  ND_PRECISE vec3 nq = N0.zxy * N0.zxy;                                           // _345 (_146.wyz)
  ND_PRECISE float nlen2 = sum3(nq);                                              // _144.w
  ND_PRECISE float ninv = CL(inversesqrt(abs(nlen2)));                            // _141.x
  ND_PRECISE vec3 N = N0 * vec3(ninv);                                            // _428
  ND_PRECISE float lenInvL = CL(inversesqrt(abs(R.d2)));                          // _141.x
  ND_PRECISE vec3 Ln = R.Lv * vec3(lenInvL);                                      // _493
  ND_PRECISE vec3 sq3 = Ln.zxy * V.v3.zxy;                                        // _511
  ND_PRECISE float sdot0 = sum3(sq3);                                             // _141.y
  ND_PRECISE vec3 nl3 = N.zxy * Ln.zxy;                                           // _530
  ND_PRECISE float NdL0 = sum3(nl3);                                              // _141.x
  ND_PRECISE float sdot = sdot0 + (-V.v1.z);
  ND_PRECISE float spot0 = sdot * V.v1.w;                                         // _560
  ND_PRECISE float spot = sat(spot0);                                             // _146.y
  ND_PRECISE float NdLw = -0.20000000298023223876953125 + NdL0;                   // _141.x
  ND_PRECISE float spotK = lmul(spot, 1.5);                                       // _578.y
  ND_PRECISE float wrap0 = 1.25 * NdLw;                                           // _597
  ND_PRECISE float wrap = sat(wrap0);                                             // _141.x
  ND_PRECISE float sa = spotK * attF;                                             // _615
  ND_PRECISE float I = sa * wrap;                                                 // _634
  ND_PRECISE vec3 c1 = vec3(I) * V.v4.xyz;                                        // _659
  vec3 alb = ndTex(0u, R.uv).xyz;
  ND_PRECISE vec3 c2 = c1 * alb;                                                  // _675
  ND_PRECISE vec3 rgb = c2 * vec3(stGate);                                        // _691
  return ndNMax(vec4(rgb, stGate), vec4(rgb, stGate));                            // _133
}

// ---------------------------------------------------------------------------------------
// ps14 (cookie: spot / paraboloid). Stages: 0 cookie (textureLod), 1 albedo, 2 RT1, 4 RT2,
// 5 depth. PS c208 type, c209 direction, c210 tangent, c211 cone offset, c212 screen, c213 proj.
vec4 ndPs14(NdFrag F, NdLocalVaryings V, bool early, bool need_alpha) {
  NdLocalPre R = ndLocalPrefix(F, V, 212u, 213u, 5u);
  ND_PRECISE float attF = sat(R.att + (-0.100000001490116119384765625));          // _160.z
  g_ndEarly = false;
  g_ndGloss = 0.0;
  if (early && attF == 0.0) {
    g_ndEarly = true;
    float alpha = 0.0;
    if (need_alpha) {
      vec4 t2e = ndTex(4u, R.uv);
      ND_PRECISE float q = t2e.z * t2e.z;                                         // _863
      ND_PRECISE float a = sat(q + 0.5);                                          // _167.w
      alpha = ndNMax(a, a);
    }
    return vec4(0.0, 0.0, 0.0, alpha);
  }
  float cookieLod = float((-abs(V.v0.x)) > 0.0);                                  // _162.w
  vec4 alb4 = ndTex(1u, R.uv);                                                    // _237
  vec4 t2 = ndTex(4u, R.uv);                                                      // _284 -> _165 = (x, y, 0, z)
  vec4 c209 = ndPsC(209u), c210 = ndPsC(210u);
  ND_PRECISE vec3 r308 = (-c209.yxz) * c210.xzy;                                  // _308
  ND_PRECISE float t2x2 = t2.x + t2.x;                                            // _161.x
  ND_PRECISE vec3 r332 = (-c209.xzy) * c210.yxz;                                  // _332
  vec3 N0 = ndDecodeRt1Ps14(ndTex(2u, R.uv));                                     // _347 (zxy order)
  ND_PRECISE float g2 = t2.y * t2.y;                                              // _405
  ND_PRECISE vec3 nq = N0 * N0;                                                   // _416
  ND_PRECISE float nlen2 = sum3(nq);                                              // _164.w
  ND_PRECISE float g512 = g2 * 512.0;                                             // _445
  g_ndGloss = g512;
  ND_PRECISE float ninv = CL(inversesqrt(abs(nlen2)));                            // _165.x
  bool isSpot = ndPsC(208u).x == 2.0;                                             // _164.w (_157.x = 2)
  ND_PRECISE float nvz = ninv * ndNMax(N0.x, N0.x);                               // _495 -> _165.z
  ND_PRECISE vec3 Lneg = R.P + (-V.v2.xyz);                                       // _510
  ND_PRECISE float nvy = ninv * ndNMax(N0.z, N0.z);                               // _526 -> _165.y
  ND_PRECISE vec3 L528 = Lneg.zxy;                                                // _528
  ND_PRECISE vec3 r542 = (r332 + (-r308)).xzy * L528;                             // _542
  ND_PRECISE float cu = sum3(r542);                                               // _167.x
  ND_PRECISE vec3 r566 = L528 * c210.zxy;                                         // _566
  ND_PRECISE float cv = sum3(r566);                                               // _167.y
  ND_PRECISE float nvx = ninv * ndNMax(N0.y, N0.y);                               // _589 -> _165.x
  ND_PRECISE vec3 r602 = L528 * (-c209.zxy);                                      // _602
  ND_PRECISE float dd = sum3(r602);                                               // _160.x
  vec3 cookie;
  if (isSpot) {
    vec4 c211 = ndPsC(211u);
    ND_PRECISE float k0 = (-c211.x) * c211.x;                                     // _635
    ND_PRECISE float k1 = k0 + 1.0;
    ND_PRECISE float k2 = CL(inversesqrt(abs(k1)));
    ND_PRECISE float k3 = k2 * c211.x;                                            // _660
    ND_PRECISE float rdd = CL(1.0 / dd);
    ND_PRECISE float k4 = k3 * rdd;                                               // _679
    ND_PRECISE vec2 r697 = vec2(k4) * vec2(cu, cv);                               // _697
    ND_PRECISE vec2 cuv = (lmul2(r697.yx, vec2(0.5)) + vec2(0.5)).yx;
    cookie = ndTexLod(0u, cuv, cookieLod + ndLodBias(0u)).xyz;                    // _726
  } else {
    ND_PRECISE vec3 lq = Lneg.zxy * Lneg.zxy;                                     // _742 (_160.wyz)
    ND_PRECISE float l2 = sum3(lq);                                               // _160.z
    ND_PRECISE float ll = sqrt(abs(l2));                                          // _160.y
    ND_PRECISE float li = CL(inversesqrt(abs(l2)));                               // _160.z
    ND_PRECISE float m0 = -dd;                                                    // _761
    ND_PRECISE float m1 = m0 * li;                                                // _776
    ND_PRECISE float m2 = m1 + 1.0;
    ND_PRECISE float m3 = m2 * ll;                                                // _795
    ND_PRECISE float m4 = CL(1.0 / m3);
    ND_PRECISE vec2 r816 = vec2(cu, cv) * vec2(m4);                               // _816
    ND_PRECISE vec2 cuv = (lmul2(r816.yx, vec2(0.5)) + vec2(0.5)).yx;
    cookie = ndTexLod(0u, cuv, cookieLod + ndLodBias(0u)).xyz;                    // _845
  }
  ND_PRECISE float t2z2 = t2.z * t2.z;                                            // _863
  ND_PRECISE float aw = sat(t2z2 + 0.5);                                          // _167.w
  ND_PRECISE vec3 ac = alb4.xyz * cookie;                                         // _885
  ND_PRECISE float vlen2 = ndVlen2(R.Vr);                                         // _160.y
  ND_PRECISE float vinv = CL(inversesqrt(abs(vlen2)));
  ND_PRECISE vec3 Vn = R.Vr * vec3(vinv);                                         // _952
  ND_PRECISE float lenInvL = CL(inversesqrt(abs(R.d2)));
  ND_PRECISE vec3 Ln = R.Lv * vec3(lenInvL);                                      // _996
  ND_PRECISE vec3 sq3 = Ln.zxy * V.v3.zxy;                                        // _1052
  ND_PRECISE float sdot0 = sum3(sq3);                                             // _160.x
  ND_PRECISE vec3 Nv = vec3(nvx, nvy, nvz);                                       // _165.xyz
  ND_PRECISE vec3 vn3 = Vn.zxy * Nv.zxy;                                          // _1076
  ND_PRECISE float VdN = sum3(vn3);                                               // _166.w
  ND_PRECISE vec4 r1104 = vec4(Vn.z, Vn.x, Vn.y, VdN) * vec4(Nv.z, Nv.x, Nv.y, 1.0);
  ND_PRECISE float VdN2 = ((r1104.x + r1104.y) + r1104.z) + r1104.w;              // _160.y
  ND_PRECISE float sdot = (-V.v1.z) + ndNMax(sdot0, sdot0);                       // _160.x
  ND_PRECISE vec3 r1137 = (-Nv) * vec3(VdN2);
  ND_PRECISE vec3 Rr = r1137 + Vn;                                                // _1139
  ND_PRECISE float spot0 = sdot * V.v1.w;                                         // _1157
  ND_PRECISE float spot = sat(spot0);                                             // _160.y
  ND_PRECISE vec3 r1169 = Ln.zxy * Rr.zxy;
  ND_PRECISE float LR = sat(sum3(r1169));                                         // _160.x
  ND_PRECISE float spotK = 1.111111164093017578125 * spot;                        // _1195
  ND_PRECISE float sa = spotK * attF;                                             // _1211
  ND_PRECISE float logLR = CL(log2(LR));
  ND_PRECISE vec3 r1220 = Ln.zxy * Nv.zxy;
  ND_PRECISE float NdL = sat(sum3(r1220));                                        // _161.y
  ND_PRECISE vec3 colF = vec3(sa) * V.v4.xyz;                                     // _1250
  ND_PRECISE float se = logLR * ndNMax(g512, g512);                               // _1266
  ND_PRECISE vec3 diffF = colF * vec3(NdL);                                       // _1284
  ND_PRECISE float specP = exp2(se);
  ND_PRECISE vec3 spec = colF * vec3(specP);                                      // _1304
  ND_PRECISE vec3 specS = spec * vec3(t2x2);                                      // _1320
  ND_PRECISE vec3 diffA = ac * diffF;                                             // _1336
  ND_PRECISE vec3 c0 = diffA + specS;                                             // _1338
  ND_PRECISE vec3 rgb = c0 * vec3(aw);                                            // _1356
  return ndNMax(vec4(rgb, aw), vec4(rgb, aw));                                    // _144
}

// ---------------------------------------------------------------------------------------
// R1 fix D18: the stage-15 PCF of ps0 / ps1. Every shadow tap is ndShadowTap(k, uv) (k = the
// tap's component in the compare vector, 0..3; the same fetch as ndTex(15u, uv)) and the
// compare result goes to ndShadowNote(cmp, ref) (cmp = the 4 compare results as 0 / 1, ref
// = the compare reference). An includer that defines ND_SHADOW_HOOKS provides both
// (nd_ov.comp: the shadow-edge test); otherwise the plain fetch and no note, so the light
// functions compute exactly what they did before (run_gpu_equiv.sh).
#ifndef ND_SHADOW_HOOKS
vec4 ndShadowTap(uint k, vec2 uv) { return ndTex(15u, uv); }
void ndShadowNote(vec4 cmp, float ref) {}
#endif

// ---------------------------------------------------------------------------------------
// ps0 (sun / moon, global). v0.xy = uv, v1 = (ray, w). Stages: 0 albedo, 1 RT1, 2 RT2,
// 4 depth, 5 stencil, 6 parabolic reflection (textureLod), 15 shadow map (4 PCF taps).
// PS c12..c15 view inverse, c17 sun direction, c18 sun colour, c37 / c38 ambient,
// c39 globalScalars, c44 screen size, c57 shadow params, c60..c63 shadow matrix,
// c208 gDeferredProjParams, c209 dReflectionParams.
vec4 ndPs0(vec4 v0, vec4 v1, vec4 eye) {
  g_ndEarly = false;
  vec2 uv = v0.xy;
  float depth = ndTex(4u, uv).x;                                                  // _222.x
  vec4 t1 = ndTex(1u, uv);                                                        // _272
  float tst = ndTex(5u, uv).z;                                                    // _218.z
  vec4 c44 = ndPsC(44u);
  ND_PRECISE vec2 r306 = lmul2(c44.xy, vec2(3.0, 7.138000011444091796875));       // _306
  vec3 N0 = ndDecodeRt1Ps0(t1);                                                   // _630.wyz
  ND_PRECISE vec2 r360 = r306 * uv;                                               // _360
  ND_PRECISE float noise0 = (r360.x + r360.y) + 0.0;                              // _221.x
  vec4 c208 = ndPsC(208u);
  ND_PRECISE float lin0 = depth * c208.z;                                         // _388
  ND_PRECISE float lin = lin0 + c208.w;                                           // _218.w
  ND_PRECISE float wl = lin * v1.w;                                               // _408
  ND_PRECISE float noise1 = noise0 * 0.15915493667125701904296875;                // _443
  ND_PRECISE float noise2 = noise1 + 0.5;
  ND_PRECISE float fnoise = fract(noise2);                                        // _448.x
  ND_PRECISE float rcp = CL(1.0 / wl);                                            // _218.w
  ND_PRECISE vec3 Vr = vec3(rcp) * v1.xyz;                                        // _468
  ND_PRECISE vec4 c15e = ndPsC(15u) + (ndPsC(12u) * eye);
  ND_PRECISE vec3 P514 = Vr.yzx + c15e.yzx;                                       // _514 = P.yzx
  vec3 Pb = ndBr3(P514.zxy);
  ND_PRECISE vec3 r514 = Pb.yzx;
  vec4 gates = ndStencilGates(tst);                                               // st = _220.x
  ND_PRECISE vec3 r570 = vec3(r514.y) * ndPsC(62u).zyx;                           // _570
  ND_PRECISE vec3 r586 = r570 + ndPsC(63u).zyx;                                   // _586
  ND_PRECISE vec3 r605 = vec3(r514.x) * ndPsC(61u).zyx;                           // _605
  ND_PRECISE vec3 r626 = vec3(r514.z) * ndPsC(60u).zyx;                           // _626
  ND_PRECISE vec3 sc = r626 + (r605 + r586);                                      // _628
  ND_PRECISE float fnoiseN = ndNMax(fnoise, fnoise);                              // _218.w
  ND_PRECISE vec3 nsq = N0 * N0;                                                  // _644 (_630.wyz)
  ND_PRECISE float nlen2 = sum3(nsq);
  ND_PRECISE float ang = 6.283185482025146484375 * fnoiseN;                       // _669 -> _223.x
  ND_PRECISE vec4 r672 = vec4(sc.x, sc.y, sc.z, ang) + vec4(256.0, 0.0, 0.0, -3.1415927410125732421875);
  ND_PRECISE float ninv = CL(inversesqrt(abs(nlen2)));                            // _218.z
  ND_PRECISE vec3 N = vec3(N0.x, N0.z, N0.y) * vec3(ninv);                        // _693 = _630.wzy * ninv
  ND_PRECISE vec3 r695 = r672.xzy;
  ND_PRECISE vec3 r697 = r695 * r695;
  ND_PRECISE float scl2 = sum3(r697);                                             // _218.z
  ND_PRECISE float k730 = 1.52587890625e-05 * scl2;                               // _730
  ND_PRECISE float fade = sat(k730);                                              // _222.w
  vec4 c60 = ndPsC(60u), c61 = ndPsC(61u), c62 = ndPsC(62u);
  ND_PRECISE vec3 r749 = vec3(N.x) * c62.zyx;                                     // _749
  ND_PRECISE float sfade = sqrt(fade);                                            // _218.z
  ND_PRECISE vec3 r759 = vec3(N.y) * c61.zyx;                                     // _759
  ND_PRECISE vec3 r789 = vec3(N.z) * c60.zyx;                                     // _789
  ND_PRECISE vec3 r791 = r789 + (r759 + r749);                                    // _791
  ND_PRECISE float k809 = sfade * 1.89999997615814208984375;                      // _809
  ND_PRECISE float k810 = k809 + 0.100000001490116119384765625;                   // _218.z
  ND_PRECISE vec3 r829 = r791.xzy * vec3(k810);                                   // _829
  ND_PRECISE vec3 r831 = r829 + vec3(sc.x, sc.z, sc.y);                           // _831 (_670.ywz)
  vec4 c57 = ndPsC(57u);
  ND_PRECISE vec2 r851 = r831.yz * c57.zz;                                        // _851
  ND_PRECISE float mz0 = ndNMax(abs(r851.x), abs(r851.y));                        // _218.z (distinct NMax)
  ND_PRECISE float c57w = ndNMax(c57.w, c57.w);                                   // _863
  ND_PRECISE float mz = mz0 + 2.0;
  ND_PRECISE float k870 = 0.5 * c57w;                                             // _870 -> _222.x
  ND_PRECISE vec2 r893 = lmul2(r851, vec2(0.5));                                  // _893
  ND_PRECISE float rmz = CL(1.0 / mz);                                            // _223.w
  ND_PRECISE vec3 r915 = vec3(r893.x, r893.y, k870) * vec3(rmz, rmz, r831.x);     // _915
  ND_PRECISE vec2 r918 = r915.xy + vec2(0.5);
  ND_PRECISE float sang = sin(r672.w);                                            // _218.z
  ND_PRECISE float u1 = (-r918.y) + 1.0;                                          // _220.x
  ND_PRECISE float cang = cos(r672.w);                                            // _218.w
  ND_PRECISE float k946 = (-sang) * 0.0023437500931322574615478515625;            // _946
  ND_PRECISE float t226x = k946 + u1;                                             // _226.x
  ND_PRECISE float k966 = sang * 0.00117187504656612873077392578125;              // _966
  ND_PRECISE float t223x = k966 + u1;                                             // _223.x
  ND_PRECISE vec3 r983 = lmul3(vec3(cang, cang, sang),
                               vec3(0.0023437500931322574615478515625, 0.001757812569849193096160888671875,
                                    0.001757812569849193096160888671875)) + vec3(r918.x, u1, r918.x);
  ND_PRECISE vec3 r997 = lmul3(vec3(cang, cang, sang),
                               vec3(-0.00117187504656612873077392578125, -0.000585937523283064365386962890625,
                                    -0.000585937523283064365386962890625)) + vec3(r918.x, u1, r918.x);
  vec3 alb = ndTex(0u, uv).xyz;                                                   // _1014 -> _220 = .zyx
  vec4 pcf;
  // Taps (D18 checked against the decoded final, lines 217-236 of
  // deferred_lighting_ps0_7B14CAC2A31D4199_final.glsl): sin / cos of _220.w = r672.w;
  // _969 = (uv, sin, cos), _981 = (u1, _918.x, _918.y, _672.w); taps _985.yx, _983.zy,
  // _997.zy, (_223.x, _997.xyz).yx; compare _1285 = (taps >= _224.w = _915.z).
  pcf.x = ndShadowTap(0u, vec2(r983.x, t226x)).x;                                 // _985.yx
  pcf.y = ndShadowTap(1u, vec2(r983.z, r983.y)).x;                                // _983.zy
  pcf.z = ndShadowTap(2u, vec2(r997.z, r997.y)).x;                                // _997.zy
  pcf.w = ndShadowTap(3u, vec2(r997.x, t223x)).x;                                 // (_223.x, _997.xyz).yx
  vec4 t2 = ndTex(2u, uv);                                                        // _1084
  ND_PRECISE float vlen2 = ndVlen2(Vr);                                           // _1100 on _468.zxy
  ND_PRECISE float g2 = t2.y * t2.y;                                              // _1125
  ND_PRECISE float specExp = g2 * 512.0;                                          // _1143
  g_ndGloss = specExp;
  ND_PRECISE float vinv = CL(inversesqrt(abs(vlen2)));
  ND_PRECISE vec3 Vn = Vr * vec3(vinv);                                           // _1164
  vec4 c18 = ndPsC(18u);
  ND_PRECISE float sunz = c18.z * c18.w;                                          // _1185
  float isTree = gates.w;                                                         // _223.w
  ND_PRECISE float suny = c18.y * c18.w;                                          // _1209
  ND_PRECISE vec3 r1227 = Vn.zxy * N.xzy;                                         // _1227
  ND_PRECISE float VdN = sum3(r1227);                                             // _222.y
  ND_PRECISE float sunx = c18.x * c18.w;                                          // _1253
  vec4 c17 = ndPsC(17u);
  ND_PRECISE vec3 r1269 = N.xzy * (-c17.zxy);                                     // _1269
  ND_PRECISE float NdL0 = sum3(r1269);                                            // _218.x
  ND_PRECISE float t2x2 = t2.x + t2.x;                                            // _221.x
  vec4 cmp = vec4(greaterThanEqual(pcf, vec4(r915.z)));                           // _1285
  ndShadowNote(cmp, r915.z);
  ND_PRECISE float satVz = sat(ndNMax(Vn.z, Vn.z));                               // _222.x
  ND_PRECISE vec4 r203 = lmul4(cmp.zwxy, vec4(0.25));                             // _203
  ND_PRECISE float shadow = ((r203.x + r203.y) + r203.z) + r203.w;                // _218.z
  ND_PRECISE float NdL = sat(ndNMax(NdL0, NdL0));                                 // _218.w
  ND_PRECISE float ish = (-shadow) + 1.0;                                         // _219.x
  ND_PRECISE float k1338 = fade * ish;                                            // _1338
  ND_PRECISE float shadowL = k1338 + shadow;                                      // _219.x
  vec3 sunCol = vec3(sunx, suny, sunz);                                           // _224.xyz
  vec4 c37 = ndPsC(37u), c38 = ndPsC(38u);
  if (isTree != 0.0) {
    ND_PRECISE vec3 r1345 = vec3(VdN, satVz, VdN) + vec3(3.0, 2.0, 1.0);          // _1345
    ND_PRECISE float d0 = r1345.y + satVz;                                        // _219.y
    ND_PRECISE float rd = CL(1.0 / d0);
    ND_PRECISE vec2 r1372 = vec2(Vn.y, Vn.x) * vec2(rd);                          // _1372
    ND_PRECISE vec2 r1375 = vec2(1.0) - (r1372 + vec2(0.5));                      // _1375
    ND_PRECISE float k1411 = Vn.z * (-0.5);                                       // _1411
    ND_PRECISE float amb = sat(k1411 + 0.5);                                      // _219.y
    ND_PRECISE vec3 r1431 = sunCol * vec3(NdL);                                   // _1431
    ND_PRECISE float w2 = sat(Vn.z + Vn.z);                                       // _218.w
    ND_PRECISE vec3 r1457 = vec3(amb) * c38.zyx;                                  // _1457
    ND_PRECISE vec3 r1462 = r1457 + c37.zyx;                                      // _1462
    ND_PRECISE float k1483 = 0.25 * r1345.x;                                      // _1483 -> _220.w
    vec3 env = ndTexLod(6u, r1375.yx, 4.0 + ndLodBias(6u)).xyz;                   // _1377 = 4
    ND_PRECISE vec3 r1500 = ((-r1462.zyx) + env).zyx * vec3(w2);                  // _1500
    ND_PRECISE vec3 r1502 = r1500 + r1462;
    ND_PRECISE vec3 r1505 = ndNMax(vec4(r1502, 0.0), vec4(r1462, 0.0)).xyz;      // _1505 (distinct)
    ND_PRECISE float k1522 = 0.25 * r1345.z;                                      // _1522
    ND_PRECISE vec3 r1539 = vec3(k1483) * r1505;                                  // _1539
    ND_PRECISE vec3 r1556 = r1431 * vec3(shadowL);                                // _1556
    ND_PRECISE vec3 r1574 = (r1556 + r1539.zyx).zyx * alb.zyx;                    // _1574 (_220.xyz = alb.zyx)
    ND_PRECISE float k1591 = k1522 * k1522;                                       // _1591
    ND_PRECISE vec3 r1608 = vec3(k1591) * r1505.zyx;                              // _1608.xyz
    ND_PRECISE vec3 r1610 = r1608 + r1574.zyx;                                    // _1610.xyz
    return vec4(r1610, 1.0);
  }
  ND_PRECISE float VdN2 = VdN + VdN;                                              // _218.z
  vec4 c209 = ndPsC(209u);
  ND_PRECISE float k1638 = c209.x * specExp;                                      // _1638
  ND_PRECISE float refl = sat(k1638);                                             // _222.w
  ND_PRECISE vec3 r1657 = Vn.zxy * vec3(Vr.z, Vr.x, Vr.y);                        // _1657 (_1642.wyz)
  ND_PRECISE float vv = sum3(r1657);                                              // _218.w
  ND_PRECISE vec3 r1691 = (-N) * vec3(VdN2);                                      // _1691
  ND_PRECISE vec3 r1693 = r1691 + Vn.zyx;                                         // _1693
  ND_PRECISE vec3 r1711 = r1693.xzy * (-c17.zxy);                                 // _1711
  ND_PRECISE float RdL = sat(sum3(r1711));                                        // _226.z
  ND_PRECISE float fr0 = 1.0 + ndNMax(-abs(VdN), -abs(VdN));                      // _218.z
  ND_PRECISE vec2 r1736 = sat2(lmul2(vec2(vv), vec2(0.0199999995529651641845703125, 0.00999999977648258209228515625)));
  ND_PRECISE float fr1 = fr0 * fr0;                                               // _1752
  ND_PRECISE vec3 r1768 = Vn * vec3(r1736.x);                                     // _1768
  ND_PRECISE vec3 r1770 = r1768 + r1693.zyx;                                      // _1770
  ND_PRECISE vec3 r1771 = r1770.zxy;
  ND_PRECISE vec3 r1781 = r1771 * r1771;
  ND_PRECISE float rl2 = sum3(r1781);                                             // _218.z
  ND_PRECISE float fres = fr1 * fr1;                                              // _1805 -> _222.x
  ND_PRECISE vec2 r1817 = lmul2(vec2(fres, refl), vec2(0.75, 4.0));               // _1817
  ND_PRECISE float rli = CL(inversesqrt(abs(rl2)));
  ND_PRECISE vec3 r1840 = r1770.yxz * vec3(rli);                                  // _1840
  ND_PRECISE float t226xb = sat(ndNMax(r1840.z, r1840.z));                        // _226.x
  ND_PRECISE vec3 r1848 = vec3(t226xb, r1817.x, RdL) + vec3(2.0, 0.25, 9.9999997473787516355514526367188e-05);
  ND_PRECISE float k218w = r1848.x + t226xb;                                      // _218.w
  ND_PRECISE float envLod = (-r1817.y) + 4.0;                                     // _218.z
  ND_PRECISE float rk = CL(1.0 / k218w);
  ND_PRECISE vec2 r1877 = r1840.xy * vec2(rk);
  ND_PRECISE vec2 r1878 = r1877 + vec2(0.5);
  ND_PRECISE vec3 r1881 = vec3(1.0) - vec3(r1736.y, r1878.x, r1878.y);            // _1881
  vec3 env = ndTexLod(6u, r1881.zy, envLod + ndLodBias(6u)).xyz;                  // _1900
  ND_PRECISE float k1919 = N.x * (-0.5);                                          // _1919 (_221.y = N.x)
  ND_PRECISE float amb = sat(k1919 + 0.5);                                        // _218.z
  ND_PRECISE vec3 r1942 = vec3(amb) * c38.zyx;
  ND_PRECISE vec2 r1949 = vec2(NdL0, specExp) + vec2(-0.25, 9.9999997473787516355514526367188e-05);
  ND_PRECISE vec3 r1966 = (r1942 + c37.zyx).zyx * vec3(t2.z);                     // _1966
  ND_PRECISE float k1983 = 1.33333337306976318359375 * r1949.x;
  ND_PRECISE float wrap = sat(k1983);                                             // _218.x
  ND_PRECISE vec3 r2002 = sunCol * vec3(wrap);
  ND_PRECISE vec3 r2018 = r2002 * vec3(shadowL);                                  // _1642.x = shadowL
  ND_PRECISE vec3 r2020 = r2018 + r1966;                                          // _2020
  ND_PRECISE float k2038 = r1840.z * 5.0;                                         // _2038 (_223.w = _1840.z)
  ND_PRECISE float fz = sat(k2038);                                               // _218.x
  ND_PRECISE float logRL = CL(log2(abs(r1848.z)));                                // _225.w
  ND_PRECISE vec4 r2061 = vec4(fz, fz, fz, r1949.y) * vec4(env.z, env.y, env.x, logRL);  // _2061
  ND_PRECISE float l17 = c17.w + c17.w;                                           // _218.w
  ND_PRECISE float specP = exp2(r2061.w);                                         // _218.x
  ND_PRECISE vec3 r2080 = sunCol * vec3(specP);
  ND_PRECISE vec3 r2091 = r2080 * vec3(shadowL);                                  // _2091
  ND_PRECISE vec3 r2108 = r2061.zyx * vec3(r1881.x);
  ND_PRECISE vec3 r2119 = r2108 * vec3(t2.z);
  ND_PRECISE vec3 r2138 = r2119 * vec3(ndPsC(39u).w);
  ND_PRECISE vec3 r2154 = r2138 * vec3(r1848.y);
  ND_PRECISE vec3 r2181 = r2091.zyx * vec3(l17);
  ND_PRECISE vec3 r2199 = (vec3(t2x2) * (r2181 + lmul3(r2154.zyx, vec3(10.0))).zyx);  // _2199
  ND_PRECISE vec3 r2217 = r2020 * alb.xyz;                                        // _2020.xyzz * _220.zyxx
  ND_PRECISE vec3 r2219 = r2217 + r2199;
  return vec4(r2219, 1.0);
}

// ---------------------------------------------------------------------------------------
// Epilogue (every family): alpha test (no write on fail) then the colour output of RT0.
// alpha_func: Xenos compare (0 never .. 7 always); the reference is shared +580.
// ndAlphaTestRef / ndColorOutputWith take the shared values as arguments (the mode-3
// selftest calls them directly, D17); ndAlphaTest / ndColorOutput read them from shared.
bool ndAlphaTestRef(float a, uint alpha_func, float ref) {
  uint f = alpha_func & 7u;
  bool pass = false;
  if (f == 1u) pass = a < ref;
  else if (f == 2u) pass = a == ref;
  else if (f == 3u) pass = a <= ref;
  else if (f == 4u) pass = a > ref;
  else if (f == 5u) pass = any(isnan(vec2(a, ref))) ? true : (a != ref);
  else if (f == 6u) pass = a >= ref;
  else if (f == 7u) pass = true;
  return pass;
}
bool ndAlphaTest(float a, uint alpha_func) {
  return ndAlphaTestRef(a, alpha_func, uintBitsToFloat(ndSharedU(kNdSharedAlphaRef)));
}

vec4 ndColorOutputWith(vec4 c, vec4 scale, vec4 mn, vec4 mx) {
  ND_PRECISE vec4 s = c * scale;                                                  // _1200
  vec4 n = mix(s, vec4(0.0), isnan(s));                                           // _1203
  vec4 lo = mix(n, mn, lessThan(n, mn));                                          // _1205
  return mix(s, mix(lo, mx, greaterThan(lo, mx)), lessThanEqual(mn, mx));
}
vec4 ndColorOutput(vec4 c) {
  vec4 scale = uintBitsToFloat(uvec4(ndSharedU(kNdSharedColorOut + 0u), ndSharedU(kNdSharedColorOut + 4u),
                                     ndSharedU(kNdSharedColorOut + 8u), ndSharedU(kNdSharedColorOut + 12u)));
  vec4 mn = uintBitsToFloat(uvec4(ndSharedU(kNdSharedColorOut + 16u), ndSharedU(kNdSharedColorOut + 20u),
                                  ndSharedU(kNdSharedColorOut + 24u), ndSharedU(kNdSharedColorOut + 28u)));
  vec4 mx = uintBitsToFloat(uvec4(ndSharedU(kNdSharedColorOut + 32u), ndSharedU(kNdSharedColorOut + 36u),
                                  ndSharedU(kNdSharedColorOut + 40u), ndSharedU(kNdSharedColorOut + 44u)));
  return ndColorOutputWith(c, scale, mn, mx);
}

// ---------------------------------------------------------------------------------------
// The other global families ps1 / ps2 / ps3 (defect D5): generated from the decoded final
// modules by quest/tools/nd/translit_globals.py; same signature as ndPs0.
#include "nd_light_globals.glsl"

#endif  // ND_LIGHT_GLSL
