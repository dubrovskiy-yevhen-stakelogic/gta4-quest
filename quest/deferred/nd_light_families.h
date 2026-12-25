// The deferred-lighting shader families of LightsToScreen (sub_8267D750), keyed by
// NativeShader::hash (the values in the R0 dump file names and in the flow dump's
// `lightc pshash=`). Families are matched by hash, never by file name.
//
// Pure header: <cstdint> only, no Vulkan or renderer types (host tests include it).
// Included both at global scope (tests) and inside namespace rex::graphics::gta4_native
// (via quest/deferred/nd_*.inc); every function is inline.
#pragma once

#include <cstdint>

namespace quest_nd {

enum NdFamily : uint8_t {          // index into the per-family statistics (16 slots)
  kNdFamPs0 = 0,                   // deferred_lighting_ps0  7B14CAC2A31D4199  sun/moon (global)
  kNdFamPs4 = 1,                   // ps4  0326CCB91A35F9C9  (no stencil gate)
  kNdFamPs5 = 2,                   // ps5  AEB7F20FE3E5BEA9  (material low7 >= 8)
  kNdFamPs6 = 3,                   // ps6  E500863CDDB98A9F  (material low7 <= 7; main family)
  kNdFamPs9 = 4,                   // ps9  23C88DA6F953E36B  (diffuse, wrap; low7 >= 8)
  kNdFamPs14 = 5,                  // ps14 30F24B010E355EC8  (cookie: spot / paraboloid)
  // Global families of the R1 dump (D5; generated transliterations, nd_light_globals.glsl):
  kNdFamPs1 = 6,                   // ps1  FF4B1BA4B364BCD3  sun (day, partial)
  kNdFamPs2 = 7,                   // ps2  97AC30BA76D5515F  moon / sky light (night)
  kNdFamPs3 = 8,                   // ps3  0A009DBC8BFE9EA9  moon (night)
  kNdFamSupportedCount = 9,
  kNdFamMark = 14,                 // stencil setup (no pixel shader)
  kNdFamUnknown = 15,              // any other pixel shader hash: unsupported
};

enum NdVsKind : uint8_t {
  kNdVsUnknown = 0,
  kNdVs3 = 1,                      // deferred_lighting_vs3 636FBE61D31C549A  contribution, base c208
  kNdVs6 = 2,                      // vs6 0872615BD9E7930D  contribution with shadow terms, base c215
  kNdVs1 = 3, kNdVs4 = 4,          // A97B1F043F720396 / A586C206814EC4AE  marks, base c208
  kNdVs2 = 5, kNdVs5 = 6,          // 22F0AB2B742F2053 / 09F5443E94B30486  marks with shadow, base c215
  kNdVs0 = 7,                      // vs0 D6F569E53F3F319C  the globals' VS (R1 dump; D4)
};

constexpr uint64_t kNdPs41Hash = 0xA11692B372C58D98ull;  // ps41 edge pass: not a light (R4)

constexpr uint64_t kNdPs0Hash = 0x7B14CAC2A31D4199ull;
constexpr uint64_t kNdPs4Hash = 0x0326CCB91A35F9C9ull;
constexpr uint64_t kNdPs5Hash = 0xAEB7F20FE3E5BEA9ull;
constexpr uint64_t kNdPs6Hash = 0xE500863CDDB98A9Full;
constexpr uint64_t kNdPs9Hash = 0x23C88DA6F953E36Bull;
constexpr uint64_t kNdPs14Hash = 0x30F24B010E355EC8ull;
constexpr uint64_t kNdPs1Hash = 0xFF4B1BA4B364BCD3ull;
constexpr uint64_t kNdPs2Hash = 0x97AC30BA76D5515Full;
constexpr uint64_t kNdPs3Hash = 0x0A009DBC8BFE9EA9ull;

constexpr uint64_t kNdVs0Hash = 0xD6F569E53F3F319Cull;

constexpr uint64_t kNdVs1Hash = 0xA97B1F043F720396ull;
constexpr uint64_t kNdVs2Hash = 0x22F0AB2B742F2053ull;
constexpr uint64_t kNdVs3Hash = 0x636FBE61D31C549Aull;
constexpr uint64_t kNdVs4Hash = 0xA586C206814EC4AEull;
constexpr uint64_t kNdVs5Hash = 0x09F5443E94B30486ull;
constexpr uint64_t kNdVs6Hash = 0x0872615BD9E7930Dull;

struct NdPsFamilyEntry { uint64_t hash; NdFamily family; };
inline constexpr NdPsFamilyEntry kNdPsFamilies[] = {
    {kNdPs0Hash, kNdFamPs0}, {kNdPs4Hash, kNdFamPs4}, {kNdPs5Hash, kNdFamPs5},
    {kNdPs6Hash, kNdFamPs6}, {kNdPs9Hash, kNdFamPs9}, {kNdPs14Hash, kNdFamPs14},
    {kNdPs1Hash, kNdFamPs1}, {kNdPs2Hash, kNdFamPs2}, {kNdPs3Hash, kNdFamPs3},
};
struct NdVsKindEntry { uint64_t hash; NdVsKind kind; };
inline constexpr NdVsKindEntry kNdVsKinds[] = {
    {kNdVs3Hash, kNdVs3}, {kNdVs6Hash, kNdVs6}, {kNdVs1Hash, kNdVs1},
    {kNdVs4Hash, kNdVs4}, {kNdVs2Hash, kNdVs2}, {kNdVs5Hash, kNdVs5},
    {kNdVs0Hash, kNdVs0},
};

// 0 hash (no pixel shader) -> kNdFamMark; unknown -> kNdFamUnknown.
inline NdFamily NdFamilyOfPs(uint64_t ps_hash) {
  if (ps_hash == 0) return kNdFamMark;
  for (const NdPsFamilyEntry& e : kNdPsFamilies)
    if (e.hash == ps_hash) return e.family;
  return kNdFamUnknown;
}

// True for the light-family pixel shaders (orphan detection, spec amendment B1: a draw
// with one of these hashes must carry a light role). ps7/8 join once hashed.
inline bool NdIsLightFamilyPs(uint64_t ps_hash) {
  const NdFamily f = NdFamilyOfPs(ps_hash);
  return f < kNdFamSupportedCount;
}

// The global (sun / moon, full-screen, role kGlobalContribution) families: varyings from
// vs0 (v0.xy = uv, v1 = (ray, 1)), replayed in part P0 against the S0 stencil.
inline bool NdFamilyIsGlobal(uint8_t family) {
  return family == kNdFamPs0 || family == kNdFamPs1 || family == kNdFamPs2 || family == kNdFamPs3;
}

inline NdVsKind NdVsKindOf(uint64_t vs_hash) {
  for (const NdVsKindEntry& e : kNdVsKinds)
    if (e.hash == vs_hash) return e.kind;
  return kNdVsUnknown;
}

// By dump short name ("deferred_lighting_vs0", or "vs0"): a fallback for a vs0 whose hash
// differs from kNdVs0Hash (E12; the capture marks such a draw provisional, D4).
inline NdVsKind NdVsKindOfName(const char* name) {
  if (!name) return kNdVsUnknown;
  const char* p = name;
  for (const char* q = name; *q; ++q)
    if (q[0] == 'v' && q[1] == 's') p = q;  // last "vs"
  if (p[0] != 'v' || p[1] != 's' || p[2] < '0' || p[2] > '9') return kNdVsUnknown;
  uint32_t n = 0;
  const char* d = p + 2;
  while (*d >= '0' && *d <= '9') n = n * 10 + uint32_t(*d++ - '0');
  if (*d != 0 && *d != '_') return kNdVsUnknown;
  switch (n) {
    case 0: return kNdVs0;
    case 1: return kNdVs1;
    case 2: return kNdVs2;
    case 3: return kNdVs3;
    case 4: return kNdVs4;
    case 5: return kNdVs5;
    case 6: return kNdVs6;
    default: return kNdVsUnknown;
  }
}

// First register of the light block (gDeferredLightType): vs1/3/4 -> c208, vs2/5/6 -> c215
// (GS DeferredLocalLightConstantBase). 0 when unknown (and for vs0).
inline uint32_t NdVsBase(NdVsKind kind) {
  switch (kind) {
    case kNdVs1: case kNdVs3: case kNdVs4: return 208;
    case kNdVs2: case kNdVs5: case kNdVs6: return 215;
    default: return 0;
  }
}

// Contribution VS whose varyings the validator rebuilds. Verified from the dumped
// final SPIR-V (decoded/*_final.glsl, every output block copy): vs3 and vs6 write
//   v0 = (lmul(Pw + (-c15e), -1), clip.w)            (c15e = c15 + c12 * eye; left eye 0)
//   v1 = (c[b].x, c[b+5].x, c[b+9].x, c[b+10].x)
//   v2 = (c[b+1].xyz, 0)
//   v3 = (lmul(c[b+2].xyz, -1), 0)
//   v4 = (c[b+11].xyz * c[b+11].www, 0)               (plain multiply in the final module)
// with b = 208 (vs3) / 215 (vs6); gl_Position.xy += shared(+552).xy * w, then y = -y.
inline bool NdVsKindSupported(NdVsKind kind) { return kind == kNdVs3 || kind == kNdVs6; }

// The globals' VS whose varyings the validator rebuilds exactly (D4; decoded from the R1
// dump, nd_shaders_r1/decoded/deferred_lighting_vs0_D6F569E53F3F319C_final.glsl): only the
// hash, not the file name, makes P0 non-provisional. vs0 reads VS c12..c14 (gViewInverse
// rows), c208 (gooDeferredLightScreenSize) and c209 (gDeferredProjParams):
//   n   = 2 a - 1 (a = the position attribute .xy; clip = (n, 0, 1))
//   v0  = (0.5 c208.z' + a.x, 0.5 c208.w' + (1 - a.y), 0, 0)    (c208.zw' = 0 if denormal / 0)
//   v1  = ((-(n.x c209.x)) c12 + ((-(n.y c209.y)) c13 + c14), 1)
//   gl_Position.xy = n + shared(+552).xy (w = 1), then y = -y; clip distance 0 = shared[35].
// nd_raymap.h NdSunMapsVs0 turns that into the pixel maps.
inline bool NdSunVsSupported(uint64_t vs_hash) { return vs_hash == kNdVs0Hash; }

inline const char* NdFamilyName(uint8_t family) {
  switch (family) {
    case kNdFamPs0: return "ps0";
    case kNdFamPs4: return "ps4";
    case kNdFamPs5: return "ps5";
    case kNdFamPs6: return "ps6";
    case kNdFamPs9: return "ps9";
    case kNdFamPs14: return "ps14";
    case kNdFamPs1: return "ps1";
    case kNdFamPs2: return "ps2";
    case kNdFamPs3: return "ps3";
    case kNdFamMark: return "mark";
    default: return "unk";
  }
}

inline const char* NdVsKindName(uint8_t kind) {
  switch (kind) {
    case kNdVs0: return "vs0";
    case kNdVs1: return "vs1";
    case kNdVs2: return "vs2";
    case kNdVs3: return "vs3";
    case kNdVs4: return "vs4";
    case kNdVs5: return "vs5";
    case kNdVs6: return "vs6";
    default: return "unk";
  }
}

// Guest texture stages each family samples (bit s = stage s), from the decoded final modules.
//   ps0: 0 albedo, 1 RT1, 2 RT2, 4 depth, 5 stencil, 6 parabolic reflection (textureLod), 15 shadow
//   ps4: 0 albedo, 1 RT1, 2 RT2, 4 depth
//   ps5/ps6: 0 albedo, 1 RT1, 2 RT2, 4 depth, 5 stencil
//   ps9: 0 albedo, 1 RT1, 2 depth, 4 stencil
//   ps14: 0 cookie (textureLod), 1 albedo, 2 RT1, 4 RT2, 5 depth
//   ps1: as ps0 (0 albedo, 1 RT1, 2 RT2, 4 depth, 5 stencil, 6 reflection textureLod, 15 shadow)
//   ps2 / ps3: 0 albedo, 1 RT1, 2 RT2, 4 depth, 5 stencil, 6 reflection (textureLod); no shadow
inline uint32_t NdFamilyTextureMask(uint8_t family) {
  switch (family) {
    case kNdFamPs0:
    case kNdFamPs1: return (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 15);
    case kNdFamPs2:
    case kNdFamPs3: return (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 6);
    case kNdFamPs4: return (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4);
    case kNdFamPs5:
    case kNdFamPs6: return (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 5);
    case kNdFamPs9: return (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4);
    case kNdFamPs14: return (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 5);
    default: return 0;
  }
}

// Stages the stock shader samples with an IMPLICIT LOD (texture(s, uv, bias)). The
// validator replaces them with textureLod(uv, lod[s] + bias), lod[s] computed on the
// host (NdImplicitLod, nd_raymap.h). Stages sampled with textureLod (ps0 s6, ps14 s0)
// keep their explicit LOD and ignore lod[s]. ps0 s15 (shadow map) is sampled with an
// implicit LOD at SHADOW-space coordinates, whose derivatives have nothing to do with
// the screen mapping: it is not in the mask (lod[15] = 0), and the validator requires
// its sampler to be LOD-independent instead (one selectable mip, min == mag, no
// anisotropy; otherwise P0 is skipped with reason shadow-lod).
inline uint32_t NdFamilyImplicitLodMask(uint8_t family) {
  switch (family) {
    case kNdFamPs0:
    case kNdFamPs1:
    case kNdFamPs2:
    case kNdFamPs3: return NdFamilyTextureMask(family) & ~((1u << 6) | (1u << 15));
    case kNdFamPs14: return NdFamilyTextureMask(family) & ~(1u << 0);
    default: return NdFamilyTextureMask(family);
  }
}

// PS registers each family reads (inclusive ranges; table): every family reads c12 and
// c15 (camera, eye patch c15 + c12 * k) except ps2 / ps3. Locals read c208..c209 (ps14
// c208..c213); ps0 / ps1 read c12..c18, c37..c39, c44, c57, c60..c63, c208, c209; ps2 /
// ps3 read c37..c39, c208, c209 only.
inline uint32_t NdFamilyLastPsRegister(uint8_t family) {
  return family == kNdFamPs14 ? 213u : 209u;
}

}  // namespace quest_nd
