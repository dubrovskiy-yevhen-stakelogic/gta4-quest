// The first HDR resolve 813 -> 823 (S2, "c823:DS resolve-convert 813->823 exp=1") is folded into the fog
// (S3, rage_postfx_e2, one draw reading 822 and 823): the resolve becomes an image SWAP (the renderer's A2
// machinery, PlanResolveSwap / ExecuteResolveSwap: texture 823 takes 813's image A, surface 813 takes
// 823's old image C), the fog samples A (raw HDR) with a POINT sampler and its pipeline variant applies
// the resolve's x2 + sanitize to that tap in the shader (fp ops transcribed from resolve_convert_ps.glsl),
// and writes its output into C - the ping-pong partner the later readers of 813 (H3 LOAD, bloom, T1,
// composite) see under the same surface object.
//
// Pure part of quest/deferred/nd_fog.inc: std only, no Vulkan or renderer types (host test
// tests/nd_fog_tests.cpp). Included at global scope (tests) and inside namespace
// rex::graphics::gta4_native (via nd_fog.inc); every function is inline.
//   * NdFogDecide       - the per-frame gate over the abstract commands of nd_gmem_probe_logic.h;
//   * NdFogCensusReaders - probe 0x400: readers of 813 / 823 around the fog (renaming safety);
//   * NdFogFoldConvert  - the SPIR-V rewrite of the fog module (x2 + sanitize after every sample
//                         of the 823 stage);
//   * NdFogCompare / NdFogVerdict - the byte-exact RGBA16F comparison of X-FOG2 and O-FOG;
//   * NdFogFilterOk / NdFogTolRole / NdFogTolVerdict - F1 (F-LIN): gta4_quest_nd_fog bit 4 keeps the fog's
//     own (LINEAR) sampler on the 823 tap, and the O-FOG sample is judged by the tolerance oracle nd-tol
//     (nd_tol_stats.h, layer L1) in new TOL_* lines.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "nd_gmem_probe_logic.h"
#include "nd_tol_stats.h"
#include "../stereo/vrs_post_logic.h"  // The O-FOG disc (FullRatePixel)

// ---- switches -------------------------------------------------------------------------------------
// gta4_quest_nd_fog (bit mask, hot reload, latched per prepared frame).
inline constexpr uint32_t kNdFogLive = 0x1u;  // R9-N: S2 as a swap, the fold variant of the fog
inline constexpr uint32_t kNdFogDry = 0x2u;   // the gate and its counters only (today's path)
// F1 (F-LIN; with kNdFogLive: value 5): the fog keeps its own sampler on the 823 tap (point or linear,
// anisotropy still off, one mip) instead of POINT. Not bit-exact (sanitize(2 lerp(A)) vs lerp(sanitize(2A))
// differ at NaN / Inf / |2A| > 65504 in the footprint and on fp16 subnormals): judged by the nd-tol oracle;
// a per-frame GPU time trip guards the path.
inline constexpr uint32_t kNdFogLinear = 0x4u;
// F1-edge (with kNdFogLive: value 13 = 1 + 4 + 8, or
// 9 with the POINT tap): the fold variant clamps the 823 tap's coordinate half a texel (+ kNdFogEdgeInset low /
// kNdFogEdgeInsetHi high, NdFogEdgeBounds) inside the eye window, so a LINEAR footprint never reaches the texels outside the window that raw A leaves undefined
// (the right eye's left window edge, x = 214 at 1440 x 1488: TOL_FAIL in 164 / 260 samples). The window of each eye is
// pushed at kNdFogEdgePushOffset (NdFogEdgeBounds; the right eye's on the stereo tape). Whole-eye frames and image
// borders push open bounds: FClamp is then the identity, the tap as value 5 bit for bit.
inline constexpr uint32_t kNdFogEdge = 0x8u;
inline constexpr uint32_t kNdFogKnown = 0xFu;
// gta4_quest_nd_gmem_probe bits owned by R9-N (above nd_gmem_probe_logic.h kNdGmKnown = 0xFF, so
// the R9 probe code never sees them).
inline constexpr uint32_t kNdGmXfog2 = 0x200u;        // X-FOG2: the fog's 823 tap linear vs POINT
inline constexpr uint32_t kNdGmXfogReaders = 0x400u;  // readers of 813 / 823 around the fog

// The rage_postfx_e2 pixel shaders (graphics_system.cpp, kPostFx): the fog is one of them; their
// final SPIR-V is kept at registration for the fold variant (a fog outside this list is refused
// "no-spirv" and its hash logged).
inline constexpr uint64_t kNdFogCandidatePs[] = {
    0x069287E9B706AA14ull, 0x0C1F9964064D7AA3ull, 0x12AA6B4951968E28ull, 0x13C1793294E91CCCull,
    0x1BC55CF06506B199ull, 0x4DD3B06417FA4EE2ull, 0x535ACDAB8AE84D82ull, 0x53906ADBE74441C6ull,
    0x5D2A71133DA823F7ull, 0x5FA9C8CFE2BB612Cull, 0x66F7207A88582716ull, 0x7756A65D296806FFull,
    0x77A9D34AA0F88798ull, 0x79E4BAAC83A1D778ull, 0x79FF334725C138CDull, 0x9649029E1999BEA9ull,
    0xA005F7FD0083D86Bull, 0xA093E51C181D7BCCull, 0xA3E5FFF7BBFAEF91ull, 0xA7381A883C76C13Dull,
    0xA8EDC99304CDD63Cull, 0xB44879A571332324ull, 0xCB3F0A003D3A715Aull, 0xCC8FC14515653417ull,
    0xD1EA20F396DD0F4Dull, 0xE1DD0C24D1077542ull, 0xE3C167BF0D3D05C6ull, 0xE51C7673729FE138ull,
    0xE8605405077361F1ull, 0xF6AEB9A606561C54ull, 0xFA0EAD0EE0963B77ull, 0xFE2FC0894C018D11ull};
inline bool NdFogCandidatePs(uint64_t hash) {
  for (uint64_t h : kNdFogCandidatePs)
    if (h == hash) return true;
  return false;
}

// ---- the gate ---------------------------------------------------------------------------------------
// What NdGmCmd does not carry about a colour resolve (nd_fog.inc builds it from the ResolveCommand,
// DecodeGuestSurfaceView, the placement owner and the destination texture image).
struct NdFogResolveFacts {
  bool valid = false;
  int32_t exponent = 0;           // NativeResolveExponent(flags)
  bool parameters_valid = false;  // format parameters (no swap, no identity mapping)
  bool full_rect = false;         // no / whole source rectangle, no / zero destination point
  uint32_t guest_source = 0;      // content view msaa type (0 1x, 1 2x, 2 4x)
  uint32_t guest_requested = 0;   // requested view msaa type
  uint32_t physical_samples = 1;  // host samples of the content source
  bool dest_rgba16f = false;      // destination R16G16B16A16_SFLOAT: the resolve sanitizes
};

enum class NdFogWhy : uint8_t {
  kOk = 0,
  kNoRoles,     // no S2 / fog in the frame
  kFogShape,    // the fog is not one draw on HDR slot 0 alone
  kFogBlend,    // blends
  kFogMask,     // slot-0 write mask is not RGBA
  kFogDepth,    // binds a depth-stencil / tests / writes / stencil
  kFogStage,    // not exactly one stage samples 823
  kBetween,     // a command in (S2, fog) touches 813 (or its EDRAM) or 823
  kReaders,     // 823 has another reader before its next write
  kT1,          // no full-surface rewrite of 823 (T1) after the fog
  kS2Exp,       // exponent != 1 or format parameters
  kS2Clear,     // S2 clears its source
  kS2Rect,      // partial resolve
  kS2Samples,   // the copy is not texel for texel (guest / host sample types)
  kS2Format,    // destination not RGBA16F (no sanitize: the fold would not be the resolve)
  kS2Source,    // S2 resolves / the fog writes 813's EDRAM through another handle (812): the swap and
                // the fog would not meet on one surface object
  kCount
};
inline constexpr const char* kNdFogWhyNames[size_t(NdFogWhy::kCount)] = {
    "ok", "roles", "fog_shape", "fog_blend", "fog_mask", "fog_depth", "fog_stage", "between",
    "readers", "t1", "s2_exp", "s2_clear", "s2_rect", "s2_samples", "s2_format", "s2_source"};
inline const char* NdFogWhyName(NdFogWhy why) {
  return size_t(why) < size_t(NdFogWhy::kCount) ? kNdFogWhyNames[size_t(why)] : "?";
}

struct NdFogDecision {
  NdFogWhy why = NdFogWhy::kNoRoles;
  size_t s2 = kNdGmNone, fog = kNdGmNone, t1 = kNdGmNone;
  uint32_t stage = 0;      // the fog's stage sampling 823
  uint32_t mask823 = 0, mask822 = 0;
  uint64_t g823 = 0;
  bool ok() const { return why == NdFogWhy::kOk; }
};

// The first resolve after `from` writing `generation` (kNdGmNone: none).
template <typename Access>
size_t NdFogNextWrite(const Access& a, size_t from, uint64_t generation) {
  for (size_t i = from + 1; i < a.size(); ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (c.kind == NdGmKind::kResolve && c.destination == generation) return i;
  }
  return kNdGmNone;
}

// `t1`: the facts of the next resolve into 823 after the fog (valid = false when there is none; the
// caller finds it with NdFogNextWrite over the same commands).
template <typename Access>
NdFogDecision NdFogDecide(const Access& a, const NdGmRoles& r, const NdFogResolveFacts& s2,
                          const NdFogResolveFacts& t1) {
  NdFogDecision d;
  if (r.s2a == kNdGmNone || r.fog == kNdGmNone || r.fog <= r.s2a || !r.hdr.Valid() || !r.g823) return d;
  d.s2 = r.s2a;
  d.fog = r.fog;
  d.g823 = r.g823;
  const auto fail = [&](NdFogWhy why) {
    d.why = why;
    return d;
  };
  const NdGmCmd& f = a.at(r.fog);
  d.mask823 = f.SampleMask(r.g823);
  d.mask822 = r.g822 ? f.SampleMask(r.g822) : 0;
  // ---- the fog: one draw writing all of HDR slot 0, nothing else (X-FOG census of R9).
  if (!f.IsDraw() || f.color_used != 1u || !f.color[0].Same(r.hdr)) return fail(NdFogWhy::kFogShape);
  // (Same() also matches the EDRAM alias 812; the swap gives 823 the image of S2's source surface
  // object and the fog must write that very object: one handle on both sides.)
  if (!f.color[0].SameHandle(r.hdr) || !a.at(r.s2a).source.SameHandle(r.hdr)) return fail(NdFogWhy::kS2Source);
  if (f.blend) return fail(NdFogWhy::kFogBlend);
  if ((f.write_mask & 0xFu) != 0xFu) return fail(NdFogWhy::kFogMask);
  if (f.depth_used || f.depth_test || f.depth_write || f.stencil) return fail(NdFogWhy::kFogDepth);
  if (!d.mask823 || (d.mask823 & (d.mask823 - 1u))) return fail(NdFogWhy::kFogStage);
  for (uint32_t s = 0; s < kNdGmMaxTex; ++s)
    if (d.mask823 >> s & 1u) d.stage = s;
  // ---- (S2, fog): after the swap 813 holds C (stale) and 823 holds A (raw): nothing may look at
  // either (813 by handle or EDRAM address: 812 shares 813's EDRAM, a materialization would read it).
  for (size_t i = r.s2a + 1; i < r.fog; ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.kind == NdGmKind::kMarker || c.kind == NdGmKind::kOther) continue;
    if (c.Attaches(r.hdr)) return fail(NdFogWhy::kBetween);
    if (c.kind == NdGmKind::kResolve && (c.source.Same(r.hdr) || c.destination == r.g823))
      return fail(NdFogWhy::kBetween);
    if (c.kind == NdGmKind::kHandoff && c.handoff_destination.Same(r.hdr)) return fail(NdFogWhy::kBetween);
    if (c.IsDraw() && c.SampleMask(r.g823)) return fail(NdFogWhy::kBetween);
  }
  // ---- 823 (= A, raw, after the swap) is read by the fog alone until it is rewritten (T1).
  d.t1 = NdFogNextWrite(a, r.fog, r.g823);
  const size_t end = d.t1 != kNdGmNone ? d.t1 : a.size();
  for (size_t i = r.fog + 1; i < end; ++i)
    if (NdGmReads(a, i, r.g823)) return fail(NdFogWhy::kReaders);
  if (d.t1 == kNdGmNone || !t1.valid || !t1.full_rect) return fail(NdFogWhy::kT1);
  // ---- S2 is a texel-for-texel x2 + sanitize copy of the whole surface, no clear.
  const NdGmCmd& c2 = a.at(r.s2a);
  if (!s2.valid || s2.exponent != 1 || s2.parameters_valid) return fail(NdFogWhy::kS2Exp);
  if (c2.ResolveClears()) return fail(NdFogWhy::kS2Clear);
  if (!s2.full_rect) return fail(NdFogWhy::kS2Rect);
  if (s2.physical_samples != 1 || s2.guest_source != s2.guest_requested) return fail(NdFogWhy::kS2Samples);
  if (!s2.dest_rgba16f) return fail(NdFogWhy::kS2Format);
  d.why = NdFogWhy::kOk;
  return d;
}

// ---- probe 0x400: readers around the fog (renaming safety) ----------------------------------------------
struct NdFogReaders {
  bool found = false;                 // S2 and the fog found
  // (S2, fog): must all be 0 for the swap.
  uint32_t hdr_between = 0;           // commands attaching 813 / resolving it (handle or EDRAM)
  uint32_t g823_between = 0;          // draws sampling 823
  uint32_t write823_between = 0;      // resolves into 823
  // After the fog.
  uint32_t r823_after_fog = 0;        // draws sampling 823 before its next write (must be 0)
  uint32_t writes823_after = 0;       // resolves into 823 after the fog (T1 is the first)
  size_t t1 = kNdGmNone;
  uint32_t r823_after_t1 = 0;         // draws sampling 823 after T1 (they read T1's output)
  uint32_t hdr_attach_after = 0;      // draws / clears attaching 813 by handle (H3 ...)
  uint32_t hdr_alias_after = 0;       // ... by EDRAM address only (812 shares it)
  uint32_t hdr_resolves_after = 0;    // resolves of 813 (T1, bloom sources)
  uint32_t hdr_samples_after = 0;     // draws sampling an in-frame resolve of 813 made after the fog
  bool Safe() const {
    return found && !hdr_between && !g823_between && !write823_between && !r823_after_fog && t1 != kNdGmNone;
  }
};

template <typename Access>
NdFogReaders NdFogCensusReaders(const Access& a, const NdGmRoles& r) {
  NdFogReaders x;
  if (r.s2a == kNdGmNone || r.fog == kNdGmNone || r.fog <= r.s2a || !r.hdr.Valid() || !r.g823) return x;
  x.found = true;
  for (size_t i = r.s2a + 1; i < r.fog; ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.Attaches(r.hdr) || (c.kind == NdGmKind::kResolve && c.source.Same(r.hdr))) ++x.hdr_between;
    if (c.IsDraw() && c.SampleMask(r.g823)) ++x.g823_between;
    if (c.kind == NdGmKind::kResolve && c.destination == r.g823) ++x.write823_between;
  }
  x.t1 = NdFogNextWrite(a, r.fog, r.g823);
  std::vector<uint64_t> from_hdr;
  for (size_t i = r.fog + 1; i < a.size(); ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.IsDraw() && c.SampleMask(r.g823)) ++(x.t1 == kNdGmNone || i < x.t1 ? x.r823_after_fog : x.r823_after_t1);
    if (c.kind == NdGmKind::kResolve && c.destination == r.g823) ++x.writes823_after;
    if (c.kind == NdGmKind::kDraw || c.kind == NdGmKind::kClear) {
      bool handle = false, alias = false;
      for (uint32_t s = 0; s < 4; ++s) {
        if (!(c.color_used >> s & 1u)) continue;
        handle |= c.color[s].SameHandle(r.hdr);
        alias |= !c.color[s].SameHandle(r.hdr) && c.color[s].Same(r.hdr);
      }
      if (handle) ++x.hdr_attach_after;
      else if (alias) ++x.hdr_alias_after;
    }
    if (c.kind == NdGmKind::kResolve && c.source.Same(r.hdr)) {
      ++x.hdr_resolves_after;
      nd_gm_detail::AddUnique(from_hdr, c.destination);
    }
    if (c.IsDraw()) {
      bool hit = false;
      for (uint64_t g : from_hdr) hit |= c.SampleMask(g) != 0;
      if (hit) ++x.hdr_samples_after;
    }
  }
  return x;
}

// ---- the fold: x2 + sanitize after the samples of the 823 stage ---------------------------------------
// resolve_convert_ps.glsl main() / sanitize_float16_color() as glslang compiled them
// (resolve_convert_ps.h, spirv-dis):
//   %674 = OpExtInst %float GLSL Exp2 %float(exponent)      exponent = int((flags >> 8) & 31) - ..
//   %675 = OpVectorTimesScalar %v4float %color %674
//   %544 = OpIsNan %v4bool %675
//   %551 = OpExtInst %v4float GLSL FClamp %675 (-65504 x4) (65504 x4)
//   %554 = OpSelect %v4float %544 (0 x4) %551
// The same five operations, in the same order, on the raw tap of A. No NoContraction / precision
// decorations on either side (a module with RelaxedPrecision is refused).
//
// The 823 stage is found as nd_spirv_earlyout.h finds the depth stage: the image of an
// OpImageSample{Implicit,Explicit}Lod is OpLoad(OpAccessChain(heap, index)) with index =
// OpCompositeExtract(OpLoad(OpAccessChain(shared, 0, stage >> 2)), stage & 3), shared = the Uniform
// variable at set 2 binding 2. Every load of an image through that index must feed only such samples
// (any other use - fetch, gather, query, a Dref / Proj sample - is refused: its value would not be
// converted). The result id of each sample is renamed (raw) and the original id becomes the OpSelect,
// so every use of the tap sees the converted value; nothing else in the module changes.
enum class NdFogFoldStatus : uint8_t { kPatched, kNoTap, kUnsupported, kInvalid };
inline const char* NdFogFoldStatusName(NdFogFoldStatus s) {
  switch (s) {
    case NdFogFoldStatus::kPatched: return "patched";
    case NdFogFoldStatus::kNoTap: return "no-tap";
    case NdFogFoldStatus::kUnsupported: return "unsupported";
    case NdFogFoldStatus::kInvalid: return "invalid";
  }
  return "?";
}
struct NdFogFoldInfo {
  const char* why = "";
  uint32_t samples = 0;      // patched OpImageSample* instructions
  uint32_t image_loads = 0;  // loads of the stage's image
  uint32_t added_words = 0;
  uint32_t edge_member = UINT32_MAX;  // (edge) the push block member read at the push offset
  bool edge_new_block = false;        // (edge) the module had no push block: one was declared
};

// F1-edge (kNdFogEdge): before every patched sample of the stage, its coordinate (a vec2) becomes
//   %b  = OpLoad %v4float (OpAccessChain %push %member)     the vec4 at push byte `push_offset`
//   %c' = FClamp(%c, %b.xy, %b.zw)
// and the sample reads %c'. The push block gets that member appended (Offset push_offset; refused when another
// member could overlap the 16 bytes, the block type has another use, or a member's type cannot be sized below
// byte 64), or is declared when the module has none (added to the entry point's interface from SPIR-V 1.4).
// Refused as well: a coordinate that is not a vec2, an Offset / ConstOffset / ConstOffsets image operand (the
// offset would move the footprint past the clamp). Bytes 48..64 of the draw layouts' push range are written by
// no one else: the renderer pushes 24 bytes at 0 (NativePushConstants; 48 with the temporal contract), the
// stereo eye block is 64..176.
inline constexpr uint32_t kNdFogEdgePushOffset = 48;
struct NdFogFoldEdge {
  uint32_t push_offset = kNdFogEdgePushOffset;
};
// quest/n1/n1_f2.inc: the stage's descriptor index read through a physical-storage-buffer pointer instead of the
// Uniform shared block at set 2 binding 2 - the DXC-compiled HLSL overrides (assets/shader_overrides,
// `vk::RawBufferLoad<uint>(g_PushConstants. SharedConstants + byte_offset)`):
//   %b = OpLoad %ulong (OpAccessChain %push_var <push_member>)     (the SharedConstants address)
//   %p = OpBitcast / OpConvertUToPtr (OpIAdd %b <byte_offset>)      (or %b itself at byte_offset 0)
//   %i = OpLoad %uint %p                                            (the descriptor index of the stage)
// allow_query: an OpImageQuerySize(Lod) / OpImageQueryLevels of the stage's image is an allowed use (tfetch2D's
// getTexture2DDimensions; F2 binds an image of the same extent and mip count). psb false: the shared-block form (the
// stock XenosRecomp modules) with allow_query. Null (every caller before N1 F2): the shared-block form exactly as
// before, queries refused.
// (f2fix) any_form: the stage's index in EITHER form (the overrides as the renderer registers them: RegisterShader's
// apply_ubo_constants rewrites their constant-offset SharedConstants loads into the Uniform shared block -
// RewriteSpirvSharedConstantsToUbo - and leaves any other load PSB). strict: every image load from a UniformConstant
// heap must have an index in one of the two forms at a constant byte offset (the stage's or another word); an image
// load with any other index refuses the module ("unclassified-image-load"): it could read the stage F2 rebinds
// without being patched.
struct NdFogFoldLocator {
  bool psb = true;           // the PSB form (else the Uniform shared block at set 2 binding 2)
  uint32_t push_member = 2;  // the push block member holding the SharedConstants address
  uint32_t byte_offset = 0;  // the stage's descriptor index: 4 * stage (the Texture2D table)
  bool allow_query = true;
  bool any_form = false;     // PSB or shared block, whichever the module uses
  bool strict = false;       // refuse an image load whose index is in neither form
};

namespace nd_fog_detail {
enum : uint32_t {
  kOpExtInstImport = 11, kOpExtInst = 12, kOpMemoryModel = 14, kOpEntryPoint = 15, kOpTypeBool = 20,
  kOpTypeInt = 21, kOpTypeFloat = 22, kOpTypeVector = 23, kOpTypePointer = 32, kOpConstant = 43,
  kOpConstantComposite = 44, kOpFunction = 54, kOpFunctionEnd = 56, kOpVariable = 59, kOpLoad = 61,
  kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpDecorate = 71, kOpCompositeExtract = 81,
  kOpCopyObject = 83, kOpSampledImage = 86, kOpImageSampleImplicitLod = 87,
  kOpImageSampleExplicitLod = 88, kOpVectorTimesScalar = 142, kOpIsNan = 156, kOpSelect = 169,
  kOpLabel = 248, kOpName = 5, kOpMemberName = 6,
  // (F1-edge)
  kOpUndef = 1, kOpLine = 8, kOpNoLine = 317, kOpTypeMatrix = 24, kOpTypeArray = 28, kOpTypeRuntimeArray = 29,
  kOpTypeStruct = 30, kOpMemberDecorate = 72, kOpVectorShuffle = 79,
  // (N1 F2: the PSB locator and the image queries it allows)
  kOpImageQuerySizeLod = 103, kOpImageQuerySize = 104, kOpImageQueryLevels = 106, kOpConvertUToPtr = 120,
  kOpBitcast = 124, kOpIAdd = 128,
};
enum : uint32_t { kStorageUniformConstant = 0, kStorageUniform = 2, kStoragePushConstant = 9 };
enum : uint32_t { kDecorationRelaxedPrecision = 0, kDecorationBinding = 33, kDecorationDescriptorSet = 34 };
enum : uint32_t { kDecorationBlock = 2, kDecorationOffset = 35 };
// Image operand bits that move the footprint (Offset, ConstOffset, ConstOffsets).
constexpr uint32_t kImageOperandsOffsets = 0x8u | 0x10u | 0x20u;
constexpr uint32_t kGlslFClamp = 43, kGlslExp2 = 29;
constexpr uint32_t kExecutionModelFragment = 4;
struct Inst {
  uint32_t at = 0, op = 0, count = 0;
};
}  // namespace nd_fog_detail

// Patches `words` in place on kPatched; otherwise `words` is unchanged. `edge` null: today's fold exactly (the
// output does not depend on the edge code below); non-null: the window clamp of F1-edge as well.
inline NdFogFoldStatus NdFogFoldConvert(std::vector<uint32_t>& words, uint32_t stage, int32_t exponent,
                                        NdFogFoldInfo* info = nullptr, const NdFogFoldEdge* edge = nullptr,
                                        const NdFogFoldLocator* locator = nullptr) {
  using namespace nd_fog_detail;
  NdFogFoldInfo local;
  NdFogFoldInfo& out = info ? *info : local;
  out = NdFogFoldInfo{};
  const auto fail = [&](NdFogFoldStatus s, const char* why) {
    out.why = why;
    return s;
  };
  if (stage >= 32) return fail(NdFogFoldStatus::kInvalid, "stage");
  if (words.size() < 5 || words[0] != 0x07230203u) return fail(NdFogFoldStatus::kInvalid, "header");
  const uint32_t n = words[3];
  if (n == 0 || n > (1u << 22)) return fail(NdFogFoldStatus::kInvalid, "bound");
  std::vector<Inst> insts;
  insts.reserve(words.size() / 4);
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (count == 0 || i + count > words.size()) return fail(NdFogFoldStatus::kInvalid, "length");
    insts.push_back({uint32_t(i), op, count});
    i += count;
  }
  const auto w = [&](const Inst& in, uint32_t k) -> uint32_t { return k < in.count ? words[in.at + k] : 0u; };
  std::vector<int32_t> def(n, -1);
  std::vector<uint32_t> storage(n, UINT32_MAX), set(n, UINT32_MAX), binding(n, UINT32_MAX);
  std::vector<uint8_t> decorated(n, 0);
  uint32_t type_float = 0, type_bool = 0, type_v4float = 0, type_v4bool = 0, type_int32 = 0, glsl = 0;
  uint32_t entry_points = 0, entry_model = UINT32_MAX;
  size_t first_function = SIZE_MAX, memory_model = SIZE_MAX;
  bool relaxed = false, in_function = false;
  // (F1-edge only: the push block and where new annotations go)
  uint32_t type_v2float = 0;
  size_t entry_k = SIZE_MAX, first_decl = SIZE_MAX;
  std::vector<uint32_t> push_vars;
  struct MemberOffset {
    uint32_t structure, member, offset;
  };
  std::vector<MemberOffset> member_offsets;
  std::vector<uint32_t> blocks;
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t op = in.op;
    if (edge && !in_function && first_decl == SIZE_MAX && memory_model != SIZE_MAX &&
        ((op >= 19 && op <= 39) || (op >= 41 && op <= 52) || op == kOpVariable || op == kOpUndef || op == kOpLine ||
         op == kOpNoLine || op == kOpFunction))
      first_decl = k;
    if (op == kOpFunction) {
      if (first_function == SIZE_MAX) first_function = k;
      in_function = true;
      if (w(in, 2) < n) def[w(in, 2)] = int32_t(k);
      continue;
    }
    if (op == kOpFunctionEnd) {
      in_function = false;
      continue;
    }
    if (in_function) {
      // Result ids of body instructions (types / no-result ops never appear here except the ones
      // below, whose word 2 is not a result: guarded by the uses we look at).
      if (op == kOpLabel) {
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
      } else if (in.count >= 3 && w(in, 2) < n && def[w(in, 2)] < 0) {
        def[w(in, 2)] = int32_t(k);
      }
      continue;
    }
    switch (op) {
      case kOpExtInstImport: {
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        const char* name = reinterpret_cast<const char*>(&words[in.at + 2]);
        const size_t bytes = size_t(in.count - 2) * 4;
        if (bytes >= 12 && std::memcmp(name, "GLSL.std.450", 12) == 0 && (bytes == 12 || name[12] == 0))
          glsl = w(in, 1);
        break;
      }
      case kOpMemoryModel: memory_model = k; break;
      case kOpEntryPoint:
        ++entry_points;
        entry_model = w(in, 1);
        entry_k = k;
        break;
      case kOpDecorate:
        if (in.count >= 3 && w(in, 1) < n) {
          decorated[w(in, 1)] = 1;
          if (w(in, 2) == kDecorationRelaxedPrecision) relaxed = true;
          if (in.count >= 4 && w(in, 2) == kDecorationDescriptorSet) set[w(in, 1)] = w(in, 3);
          if (in.count >= 4 && w(in, 2) == kDecorationBinding) binding[w(in, 1)] = w(in, 3);
          if (w(in, 2) == kDecorationBlock) blocks.push_back(w(in, 1));
        }
        break;
      case kOpMemberDecorate:
        if (in.count >= 5 && w(in, 3) == kDecorationOffset) member_offsets.push_back({w(in, 1), w(in, 2), w(in, 4)});
        break;
      case kOpTypeBool:
        type_bool = w(in, 1);
        if (type_bool < n) def[type_bool] = int32_t(k);
        break;
      case kOpTypeInt:
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        if (w(in, 2) == 32) type_int32 = w(in, 1);
        break;
      case kOpTypeFloat:
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        if (w(in, 2) == 32) type_float = w(in, 1);
        break;
      case kOpTypeVector:
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        if (type_float && w(in, 2) == type_float && w(in, 3) == 4) type_v4float = w(in, 1);
        if (type_bool && w(in, 2) == type_bool && w(in, 3) == 4) type_v4bool = w(in, 1);
        if (type_float && w(in, 2) == type_float && w(in, 3) == 2 && !type_v2float) type_v2float = w(in, 1);
        break;
      case kOpConstant:
        if (w(in, 2) < n) def[w(in, 2)] = int32_t(k);
        break;
      case kOpVariable:
        if (w(in, 2) < n) {
          def[w(in, 2)] = int32_t(k);
          storage[w(in, 2)] = w(in, 3);
          if (w(in, 3) == kStoragePushConstant) push_vars.push_back(w(in, 2));
        }
        break;
      default:
        if (op >= 19 && op <= 39 && in.count >= 2 && w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        else if (op >= 41 && op <= 52 && in.count >= 3 && w(in, 2) < n) def[w(in, 2)] = int32_t(k);
        break;
    }
  }
  (void)type_int32;
  if (entry_points != 1 || entry_model != kExecutionModelFragment) return fail(NdFogFoldStatus::kUnsupported, "entry");
  if (relaxed) return fail(NdFogFoldStatus::kUnsupported, "relaxed-precision");
  if (first_function == SIZE_MAX || memory_model == SIZE_MAX) return fail(NdFogFoldStatus::kInvalid, "layout");
  if (!type_float || !type_bool || !type_v4float) return fail(NdFogFoldStatus::kUnsupported, "types");
  uint32_t shared_var = 0;
  for (uint32_t id = 1; id < n; ++id)
    if (storage[id] == kStorageUniform && set[id] == 2 && binding[id] == 2) shared_var = id;
  if (!shared_var && !(locator && (locator->psb || locator->any_form)))
    return fail(NdFogFoldStatus::kUnsupported, "shared");
  const auto def_inst = [&](uint32_t id) -> const Inst* {
    return id < n && def[id] >= 0 ? &insts[size_t(def[id])] : nullptr;
  };
  const auto constant = [&](uint32_t id) -> int64_t {
    const Inst* in = def_inst(id);
    if (!in || in->op != kOpConstant || in->count != 4) return -1;
    const Inst* t = def_inst(w(*in, 1));
    if (!t || t->op != kOpTypeInt || w(*t, 2) != 32) return -1;
    return int64_t(w(*in, 3));
  };
  // a 32- or 64-bit integer constant's value (-1: not one, or >= 2^32)
  const auto constant_any = [&](uint32_t id) -> int64_t {
    const Inst* in = def_inst(id);
    if (!in || in->op != kOpConstant || (in->count != 4 && in->count != 5)) return -1;
    const Inst* t = def_inst(w(*in, 1));
    if (!t || t->op != kOpTypeInt) return -1;
    if (w(*t, 2) == 32 && in->count == 4) return int64_t(w(*in, 3));
    if (w(*t, 2) == 64 && in->count == 5) return w(*in, 4) ? -1 : int64_t(w(*in, 3));
    return -1;
  };
  // the PSB form: %i = OpLoad(OpBitcast(OpIAdd(OpLoad(OpAccessChain(push, member)), offset))) - its byte offset
  // (-1: not this form). any offset: strict classifies the other stages' loads with it.
  const auto psb_offset = [&](uint32_t index) -> int64_t {
    if (!locator) return -1;
    const Inst* load = def_inst(index);
    while (load && load->op == kOpCopyObject) load = def_inst(w(*load, 3));
    if (!load || load->op != kOpLoad || load->count < 4) return -1;
    const Inst* ptr = def_inst(w(*load, 3));
    if (!ptr || (ptr->op != kOpBitcast && ptr->op != kOpConvertUToPtr) || ptr->count != 4) return -1;
    uint32_t base = w(*ptr, 3);
    int64_t offset = 0;
    const Inst* add = def_inst(base);
    if (add && add->op == kOpIAdd && add->count == 5) {
      const int64_t a = constant_any(w(*add, 3)), b = constant_any(w(*add, 4));
      if (a >= 0 && b < 0) {
        offset = a;
        base = w(*add, 4);
      } else if (b >= 0 && a < 0) {
        offset = b;
        base = w(*add, 3);
      } else {
        return -1;
      }
    }
    const Inst* base_load = def_inst(base);
    if (!base_load || base_load->op != kOpLoad || base_load->count < 4) return -1;
    const Inst* chain = def_inst(w(*base_load, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) || chain->count != 5)
      return -1;
    const uint32_t var = w(*chain, 3);
    if (var >= n || storage[var] != kStoragePushConstant) return -1;
    return constant_any(w(*chain, 4)) == int64_t(locator->push_member) ? offset : -1;
  };
  const auto is_psb_index = [&](uint32_t index) { return psb_offset(index) == int64_t(locator->byte_offset); };
  // The shared-block form: %i = OpCompositeExtract(OpLoad(OpAccessChain(shared_var, 0, reg)), comp) - its byte
  // offset 16 * reg + 4 * comp (-1: not this form; the null locator's match is today's: reg stage >> 2, comp stage & 3).
  const auto shared_offset = [&](uint32_t index) -> int64_t {
    if (!shared_var) return -1;
    const Inst* extract = def_inst(index);
    while (extract && extract->op == kOpCopyObject) extract = def_inst(w(*extract, 3));
    if (!extract || extract->op != kOpCompositeExtract || extract->count != 5 || w(*extract, 4) > 3u) return -1;
    const Inst* load = def_inst(w(*extract, 3));
    if (!load || load->op != kOpLoad) return -1;
    const Inst* chain = def_inst(w(*load, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) || chain->count != 6 ||
        w(*chain, 3) != shared_var)
      return -1;
    const int64_t reg = constant(w(*chain, 5));
    if (constant(w(*chain, 4)) != 0 || reg < 0) return -1;
    return 16 * reg + 4 * int64_t(w(*extract, 4));
  };
  const auto is_stage_index = [&](uint32_t index) {
    if (locator && locator->any_form)
      return is_psb_index(index) || shared_offset(index) == int64_t(locator->byte_offset);
    if (locator && locator->psb) return is_psb_index(index);
    return shared_offset(index) == int64_t(4u * stage);
  };
  // Image loads of the stage: OpLoad(OpAccessChain(UniformConstant heap, stage index)).
  std::vector<uint8_t> stage_image(n, 0), stage_sampled(n, 0);
  size_t body_begin = first_function;
  for (size_t k = body_begin; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    // (strict) every image load: through a heap chain whose index is in one of the two forms
    if (locator && locator->strict && in.op == kOpLoad && in.count >= 4) {
      const Inst* type = def_inst(w(in, 1));
      if (type && type->op == 25u /*OpTypeImage*/) {
        const Inst* c = def_inst(w(in, 3));
        const bool heap_chain = c && (c->op == kOpAccessChain || c->op == kOpInBoundsAccessChain) && c->count == 5 &&
                                w(*c, 3) < n && storage[w(*c, 3)] == kStorageUniformConstant;
        if (!heap_chain || (psb_offset(w(*c, 4)) < 0 && shared_offset(w(*c, 4)) < 0) ||
            (in.count != 4 && is_stage_index(w(*c, 4))))
          return fail(NdFogFoldStatus::kUnsupported, "unclassified-image-load");
      }
    }
    if (in.op != kOpLoad || in.count != 4) continue;
    const Inst* chain = def_inst(w(in, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) || chain->count != 5) continue;
    const uint32_t heap = w(*chain, 3);
    if (heap >= n || storage[heap] != kStorageUniformConstant) continue;
    if (!is_stage_index(w(*chain, 4))) continue;
    if (w(in, 2) < n) {
      // (sampler heaps are indexed by the sampler word of the shared block, not the texture word;
      // an image load through the texture index is what we look for)
      stage_image[w(in, 2)] = 1;
      ++out.image_loads;
    }
  }
  if (!out.image_loads) return fail(NdFogFoldStatus::kNoTap, "no-image-load");
  // Every use of a stage image / its sampled images: OpSampledImage -> OpImageSample{Imp,Exp}Lod v4.
  std::vector<size_t> samples;
  for (size_t k = body_begin; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (in.op == kOpFunction || in.op == kOpFunctionEnd || in.op == kOpLabel) continue;
    // Which operand words are ids is op specific; a conservative scan: any word equal to a stage
    // image id outside the allowed positions is a use we cannot convert. Literal words that collide
    // with an id are possible only in the few ops with literals - the ones we allow are handled.
    for (uint32_t pos = 1; pos < in.count; ++pos) {
      const uint32_t v = w(in, pos);
      if (v >= n) continue;
      if (stage_image[v]) {
        if (in.op == kOpSampledImage && pos == 3) {
          stage_sampled[w(in, 2)] = 1;
          continue;
        }
        if (in.op == kOpLoad && pos == 2) continue;  // its own result word
        // (N1 F2: the extent / level count of the stage's image - F2 binds one of the same shape)
        if (locator && locator->allow_query && pos == 3 &&
            (in.op == kOpImageQuerySizeLod || in.op == kOpImageQuerySize || in.op == kOpImageQueryLevels))
          continue;
        // OpName / OpDecorate are outside functions; anything here is a real use.
        return fail(NdFogFoldStatus::kUnsupported, "image-use");
      }
      if (stage_sampled[v]) {
        if (in.op == kOpSampledImage && pos == 2) continue;
        if ((in.op == kOpImageSampleImplicitLod || in.op == kOpImageSampleExplicitLod) && pos == 3) {
          if (w(in, 1) != type_v4float) return fail(NdFogFoldStatus::kUnsupported, "sample-type");
          if (w(in, 2) < n && decorated[w(in, 2)]) return fail(NdFogFoldStatus::kUnsupported, "decorated-result");
          samples.push_back(k);
          continue;
        }
        return fail(NdFogFoldStatus::kUnsupported, "sampled-use");
      }
    }
  }
  if (samples.empty()) return fail(NdFogFoldStatus::kNoTap, "no-sample");
  // ---- the coordinates and the push block member (nothing is changed before every check passed) ----
  uint32_t push_var = 0, push_struct = 0, push_member = 0, push_ptr_v4 = 0;
  size_t push_struct_k = SIZE_MAX;
  bool new_block = false, add_interface = false;
  if (edge) {
    const uint32_t p = edge->push_offset;
    if (p % 16u || p > 4096u) return fail(NdFogFoldStatus::kInvalid, "edge-offset");
    if (first_decl == SIZE_MAX || entry_k == SIZE_MAX || first_decl > first_function)
      return fail(NdFogFoldStatus::kInvalid, "edge-layout");
    if (!type_v2float) return fail(NdFogFoldStatus::kUnsupported, "edge-coord");
    for (size_t k : samples) {
      const Inst& in = insts[k];
      const uint32_t coord = w(in, 4);
      const Inst* cd = def_inst(coord);
      if (!cd || cd->count < 3 || w(*cd, 2) != coord || w(*cd, 1) != type_v2float)
        return fail(NdFogFoldStatus::kUnsupported, "edge-coord");
      if (in.count >= 6 && (w(in, 5) & kImageOperandsOffsets)) return fail(NdFogFoldStatus::kUnsupported, "edge-offset-operand");
    }
    if (push_vars.size() > 1) return fail(NdFogFoldStatus::kUnsupported, "edge-push-vars");
    // Byte size of a member type (0: not sized here).
    const auto type_size = [&](uint32_t t) -> uint32_t {
      const Inst* ti = def_inst(t);
      if (!ti) return 0;
      if (ti->op == kOpTypeInt || ti->op == kOpTypeFloat) return w(*ti, 2) / 8;
      if (ti->op == kOpTypeVector) {
        const Inst* c = def_inst(w(*ti, 2));
        if (!c || (c->op != kOpTypeInt && c->op != kOpTypeFloat)) return 0;
        return w(*ti, 3) * (w(*c, 2) / 8);
      }
      if (ti->op == kOpTypeMatrix) return w(*ti, 3) * 16u;  // (columns of <= 16 bytes, stride 16: an upper bound)
      return 0;
    };
    if (push_vars.size() == 1) {
      push_var = push_vars[0];
      const Inst* var = def_inst(push_var);
      const Inst* ptr = var ? def_inst(w(*var, 1)) : nullptr;
      if (!ptr || ptr->op != kOpTypePointer || w(*ptr, 2) != kStoragePushConstant)
        return fail(NdFogFoldStatus::kUnsupported, "edge-push-type");
      push_struct = w(*ptr, 3);
      const Inst* st = def_inst(push_struct);
      if (!st || st->op != kOpTypeStruct) return fail(NdFogFoldStatus::kUnsupported, "edge-push-type");
      push_struct_k = size_t(def[push_struct]);
      if (def[type_v4float] < 0 || size_t(def[type_v4float]) > push_struct_k)
        return fail(NdFogFoldStatus::kUnsupported, "edge-push-order");
      if (std::find(blocks.begin(), blocks.end(), push_struct) == blocks.end())
        return fail(NdFogFoldStatus::kUnsupported, "edge-push-block");
      // The block type has exactly one use: the push variable's pointer (a member appended changes every use).
      uint32_t uses = 0;
      for (size_t k = 0; k < first_function; ++k) {
        const Inst& g = insts[k];
        if (g.op == kOpTypePointer && w(g, 3) == push_struct) ++uses;
        if ((g.op == kOpTypeArray || g.op == kOpTypeRuntimeArray) && w(g, 2) == push_struct) ++uses;
        if (g.op == kOpTypeStruct)
          for (uint32_t pos = 2; pos < g.count; ++pos) uses += w(g, pos) == push_struct ? 1u : 0u;
        if (g.op == kOpTypePointer && w(g, 2) == kStoragePushConstant && w(g, 3) == type_v4float && !push_ptr_v4)
          push_ptr_v4 = w(g, 1);
      }
      if (uses != 1) return fail(NdFogFoldStatus::kUnsupported, "edge-push-uses");
      push_member = st->count - 2;
      for (uint32_t m = 0; m < push_member; ++m) {
        int64_t off = -1;
        for (const MemberOffset& mo : member_offsets)
          if (mo.structure == push_struct && mo.member == m) off = int64_t(mo.offset);
        if (off < 0) return fail(NdFogFoldStatus::kUnsupported, "edge-push-layout");
        const uint32_t size = type_size(w(*st, 2 + m));
        if (!size) {
          if (off < int64_t(p) + 16) return fail(NdFogFoldStatus::kUnsupported, "edge-push-layout");
          continue;
        }
        if (off < int64_t(p) + 16 && off + int64_t(size) > int64_t(p))
          return fail(NdFogFoldStatus::kUnsupported, "edge-push-overlap");
      }
    } else {
      new_block = true;
      add_interface = words[1] >= 0x00010400u;  // (SPIR-V 1.4: every global the entry point uses is listed)
    }
  }
  // ---- new ids ----
  uint32_t bound = n;
  std::vector<uint32_t> import_words, globals;
  const auto emit = [](std::vector<uint32_t>& v, uint32_t op, std::initializer_list<uint32_t> args) {
    v.push_back(uint32_t((args.size() + 1) << 16) | op);
    v.insert(v.end(), args.begin(), args.end());
  };
  if (!glsl) {
    glsl = bound++;
    import_words.push_back(uint32_t(6u << 16) | kOpExtInstImport);
    import_words.push_back(glsl);
    const char name[16] = "GLSL.std.450";
    uint32_t packed[4];
    std::memcpy(packed, name, 16);
    import_words.insert(import_words.end(), packed, packed + 4);
  }
  if (!type_v4bool) {
    type_v4bool = bound++;
    emit(globals, kOpTypeVector, {type_v4bool, type_bool, 4});
  }
  const auto f32 = [&](float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    const uint32_t id = bound++;
    emit(globals, kOpConstant, {type_float, id, bits});
    return id;
  };
  const uint32_t c_exp = f32(float(exponent));
  const uint32_t c_lo = f32(-65504.0f), c_hi = f32(65504.0f), c_zero = f32(0.0f);
  const uint32_t c_lo4 = bound++, c_hi4 = bound++, c_zero4 = bound++;
  emit(globals, kOpConstantComposite, {type_v4float, c_lo4, c_lo, c_lo, c_lo, c_lo});
  emit(globals, kOpConstantComposite, {type_v4float, c_hi4, c_hi, c_hi, c_hi, c_hi});
  emit(globals, kOpConstantComposite, {type_v4float, c_zero4, c_zero, c_zero, c_zero, c_zero});
  // (F1-edge: the push block / member, its pointer and index; the annotations go before the first type)
  std::vector<uint32_t> annotations;
  uint32_t edge_index = 0;
  if (edge) {
    if (!type_int32) {
      type_int32 = bound++;
      emit(globals, kOpTypeInt, {type_int32, 32, 1});
    }
    if (new_block) {
      push_struct = bound++;
      const uint32_t ptr = bound++;
      push_var = bound++;
      push_member = 0;
      emit(globals, kOpTypeStruct, {push_struct, type_v4float});
      emit(globals, kOpTypePointer, {ptr, kStoragePushConstant, push_struct});
      emit(globals, kOpVariable, {ptr, push_var, kStoragePushConstant});
      emit(annotations, kOpDecorate, {push_struct, kDecorationBlock});
    }
    emit(annotations, kOpMemberDecorate, {push_struct, push_member, kDecorationOffset, edge->push_offset});
    if (!push_ptr_v4) {
      push_ptr_v4 = bound++;
      emit(globals, kOpTypePointer, {push_ptr_v4, kStoragePushConstant, type_v4float});
    }
    edge_index = bound++;
    emit(globals, kOpConstant, {type_int32, edge_index, push_member});
    out.edge_member = push_member;
    out.edge_new_block = new_block;
  }
  // ---- assemble ----
  std::vector<uint32_t> result;
  result.reserve(words.size() + 64 + samples.size() * (edge ? 64 : 32));
  result.insert(result.end(), words.begin(), words.begin() + 5);
  size_t next_sample = 0;
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (k == memory_model) result.insert(result.end(), import_words.begin(), import_words.end());
    if (edge && k == first_decl) result.insert(result.end(), annotations.begin(), annotations.end());
    if (k == first_function) result.insert(result.end(), globals.begin(), globals.end());
    const bool sample_here = next_sample < samples.size() && samples[next_sample] == k;
    uint32_t clamped_coord = 0;
    if (edge && sample_here) {
      // %b = push vec4 (lo.xy, hi.xy); %c' = FClamp(%c, %b.xy, %b.zw) before the sample.
      const uint32_t b_ptr = bound++, b = bound++, lo = bound++, hi = bound++;
      clamped_coord = bound++;
      std::vector<uint32_t> code;
      emit(code, kOpAccessChain, {push_ptr_v4, b_ptr, push_var, edge_index});
      emit(code, kOpLoad, {type_v4float, b, b_ptr});
      emit(code, kOpVectorShuffle, {type_v2float, lo, b, b, 0, 1});
      emit(code, kOpVectorShuffle, {type_v2float, hi, b, b, 2, 3});
      emit(code, kOpExtInst, {type_v2float, clamped_coord, glsl, kGlslFClamp, w(in, 4), lo, hi});
      result.insert(result.end(), code.begin(), code.end());
    }
    const size_t at = result.size();
    result.insert(result.end(), words.begin() + in.at, words.begin() + in.at + in.count);
    if (edge && !new_block && k == push_struct_k) {  // the push block gains the vec4 member
      result[at] = ((in.count + 1) << 16) | in.op;
      result.push_back(type_v4float);
    }
    if (edge && add_interface && k == entry_k) {  // (SPIR-V >= 1.4: the new push variable in the interface)
      result[at] = ((in.count + 1) << 16) | in.op;
      result.push_back(push_var);
    }
    if (clamped_coord) result[at + 4] = clamped_coord;
    if (sample_here) {
      ++next_sample;
      const uint32_t original = result[at + 2];
      const uint32_t raw = bound++;
      result[at + 2] = raw;
      const uint32_t e = bound++, scaled = bound++, nan = bound++, clamped = bound++;
      std::vector<uint32_t> code;
      emit(code, kOpExtInst, {type_float, e, glsl, kGlslExp2, c_exp});
      emit(code, kOpVectorTimesScalar, {type_v4float, scaled, raw, e});
      emit(code, kOpIsNan, {type_v4bool, nan, scaled});
      emit(code, kOpExtInst, {type_v4float, clamped, glsl, kGlslFClamp, scaled, c_lo4, c_hi4});
      emit(code, kOpSelect, {type_v4float, original, nan, c_zero4, clamped});
      result.insert(result.end(), code.begin(), code.end());
      ++out.samples;
    }
  }
  result[3] = bound;
  out.added_words = uint32_t(result.size() - words.size());
  out.why = "";
  words = std::move(result);
  return NdFogFoldStatus::kPatched;
}

// ---- comparison (X-FOG2, O-FOG) -------------------------------------------------------------------------
// RGBA16F, 8 bytes per pixel, byte for byte (NaN payloads and signed zeros count: the comparison is on
// the stored bits). `window` [x0, x1) x [y0, y1) (clamped to the image); empty = the whole image.
struct NdFogRect {
  uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
};
struct NdFogDiff {
  uint64_t px = 0, win_px = 0, win_diff = 0, full_diff = 0;
  int64_t first_x = -1, first_y = -1;  // first differing pixel inside the window (else outside)
  uint32_t bx0 = UINT32_MAX, by0 = UINT32_MAX, bx1 = 0, by1 = 0;  // bbox of the window's differences
};
// NdFogCompareIf takes a pixel predicate `in(x, y)` (nd_tol_stats.h NdTolAllPixels = every pixel, NdFogCompare); a
// refused pixel is neither counted nor compared (the O-FOG disc of gta4_quest_vrs_post bit 2).
template <typename In>
inline NdFogDiff NdFogCompareIf(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                                size_t row_bytes, NdFogRect window, const In& in) {
  constexpr bool kAll = std::is_same_v<In, NdTolAllPixels>;
  (void)in;
  NdFogDiff d;
  if (!a || !b || !width || !height || row_bytes < size_t(width) * 8) return d;
  if (window.Empty()) window = {0, 0, width, height};
  window.x1 = window.x1 > width ? width : window.x1;
  window.y1 = window.y1 > height ? height : window.y1;
  int64_t out_x = -1, out_y = -1;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* ra = a + size_t(y) * row_bytes;
    const uint8_t* rb = b + size_t(y) * row_bytes;
    const bool row_in = y >= window.y0 && y < window.y1;
    bool fast_row = false;
    if constexpr (kAll) fast_row = std::memcmp(ra, rb, size_t(width) * 8) == 0;
    if (fast_row) {
      d.px += width;
      if (row_in && window.x1 > window.x0) d.win_px += window.x1 - window.x0;
      continue;
    }
    for (uint32_t x = 0; x < width; ++x) {
      if constexpr (!kAll) {
        if (!in(x, y)) continue;
      }
      const bool in_win = row_in && x >= window.x0 && x < window.x1;
      ++d.px;
      if (in_win) ++d.win_px;
      if (std::memcmp(ra + size_t(x) * 8, rb + size_t(x) * 8, 8) == 0) continue;
      ++d.full_diff;
      if (in_win) {
        if (!d.win_diff) {
          d.first_x = x;
          d.first_y = y;
        }
        ++d.win_diff;
        d.bx0 = x < d.bx0 ? x : d.bx0;
        d.by0 = y < d.by0 ? y : d.by0;
        d.bx1 = x + 1 > d.bx1 ? x + 1 : d.bx1;
        d.by1 = y + 1 > d.by1 ? y + 1 : d.by1;
      } else if (out_x < 0) {
        out_x = x;
        out_y = y;
      }
    }
  }
  if (!d.win_diff && d.full_diff) {
    d.first_x = out_x;
    d.first_y = out_y;
  }
  return d;
}
inline NdFogDiff NdFogCompare(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                              size_t row_bytes, NdFogRect window) {
  return NdFogCompareIf(a, b, width, height, row_bytes, window, NdTolAllPixels{});
}

// O-FOG alternatives (gta4_quest_nd_fog_oracle_alt) on an R9-N frame, B into the twin:
//   0 cross      B = today's path: A converted by the resolve shader itself (S2's constants), the
//                stock fog module on it (must be exact);
//   1 identity   B = the fold variant again on raw A (harness control, must be exact);
//   2 no-convert B = the stock fog module on raw A (negative control: must differ);
//   3 interior   (F1-edge) B = the fold WITHOUT the window clamp (kNdFogVariant) on the same raw A,
//                twin seeded as identity; compared inside the eye window narrowed by kNdFogInteriorInset texels
//                on every clamped side (NdFogInteriorRect): must be exact there - the clamp is the identity off
//                the edge band, so a wrong window (another eye's, another coordinate system), a lost push or a
//                misplaced push member shows here, which identity (the clamp on both sides) cannot see; the
//                band itself is checked for new fp16 specials (NdFogStripCompare). On a frame without the
//                clamp (value 5, whole eye) it is identity on the narrowed window.
// X-FOG2 (probe 0x200) on a today's-path frame: alt 0 = B with the POINT sampler on 823 (the probe:
// must be exact), alt 1 = B with the fog's own (linear) sampler (harness control, exact).
inline constexpr uint32_t kNdFogAltCross = 0, kNdFogAltIdentity = 1, kNdFogAltNoConvert = 2, kNdFogAltInterior = 3;
inline constexpr uint32_t kNdFogAltCount = 4;
inline const char* NdFogAltName(uint32_t alt, bool xfog2) {
  if (xfog2) return alt == 0 ? "point" : alt == 1 ? "identity" : "?";
  return alt == 0 ? "cross" : alt == 1 ? "identity" : alt == 2 ? "no-convert" : alt == 3 ? "interior" : "?";
}
inline bool NdFogAltIsControl(uint32_t alt, bool xfog2) { return !xfog2 && alt == kNdFogAltNoConvert; }
// The compared region: the eye window when the frame renders windows, else the whole eye.
// exact / DIFF for the probes and the cross / identity samples; control-ok / CONTROL-FAILED for the
// negative control; INVALID when nothing was compared.
inline const char* NdFogVerdict(uint32_t alt, bool xfog2, const NdFogDiff& d, bool windowed) {
  const uint64_t compared = windowed ? d.win_px : d.px;
  const uint64_t diff = windowed ? d.win_diff : d.full_diff;
  if (!compared) return "INVALID";
  if (NdFogAltIsControl(alt, xfog2)) return diff ? "control-ok" : "CONTROL-FAILED";
  return diff ? "DIFF" : "exact";
}

// The fog oracle's sample schedule: every `period`-th eligible frame, the eye pair compared in one
// sample (both eyes read back); `eligible_count` counts eligible frames (from 1).
inline bool NdFogSampleDue(uint64_t eligible_count, uint32_t period) {
  return period && eligible_count && eligible_count % period == 0;
}

// ---- F1 (F-LIN) ------------------------------------------------------------------------------------------
// The fold's tap filter gate (NdFogPlanCommit, the effective sampler key of the 823 stage). Filters as the
// xenos::TextureFilter values (0 point, 1 linear; 2 / 3 never reach a resolved key and are refused).
//   linear bit off (today's R9-N): min = mag = point, anisotropy off (the exact POINT path);
//   linear bit on (F1): min, mag in {point, linear}, anisotropy off, and the 823 image has one mip (a
//   second mip level would hold content S2 never wrote). `aniso_off` is then the caller's reading of
//   TODAY's sampler (the stock fetch's effective key): the live fetch has its anisotropy forced off, so the
//   edited key cannot tell whether the fold changes the tap.
// The border gate (a border-clamped tap returns the border colour, which the fold would double) stays the
// caller's, for both.
inline constexpr uint32_t kNdFogFilterPoint = 0, kNdFogFilterLinear = 1;
enum class NdFogFilter : uint8_t { kOk, kFilter, kAniso, kMips };
inline NdFogFilter NdFogFilterOk(bool linear_bit, uint32_t min_filter, uint32_t mag_filter, bool aniso_off,
                                 uint32_t mip_levels) {
  const auto ok = [&](uint32_t f) {
    return f == kNdFogFilterPoint || (linear_bit && f == kNdFogFilterLinear);
  };
  if (!ok(min_filter) || !ok(mag_filter)) return NdFogFilter::kFilter;
  if (!aniso_off) return NdFogFilter::kAniso;
  if (linear_bit && mip_levels != 1) return NdFogFilter::kMips;
  return NdFogFilter::kOk;
}

// The nd-tol role of an O-FOG sample (gta4_quest_nd_fog_oracle_alt / _neg): alt 1 identity (EXACT
// required), alt 2 no-convert (a negative control: TOL_FAIL required -> CONTROL_OK), alt 0 cross (the
// candidate: today's path in B). gta4_quest_nd_fog_oracle_neg 1 (shift) makes any sample a negative
// control; neg 2 (+2 codes of G in a 32 x 32 block) the block control (ge2 == cc2 == 1024 exactly: meant on
// top of alt 1 or a passing alt 0). X-FOG2 samples are exact probes: no TOL line.
inline NdTolRole NdFogTolRole(uint32_t alt, uint32_t neg) {
  if (neg == kNdTolNegBlock) return NdTolRole::kBlock;
  if (neg == kNdTolNegShift || alt == kNdFogAltNoConvert) return NdTolRole::kControl;
  if (alt == kNdFogAltIdentity || alt == kNdFogAltInterior) return NdTolRole::kIdentity;  // (interior: EXACT too)
  return NdTolRole::kCandidate;
}
// L1 statistics of one eye: `a` = the fog's real output (the fold), `b` = the twin (B), RGBA16F, window as
// NdFogCompare's (empty = the whole image).
inline NdTolStats NdFogTolCompare(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                                  size_t row_bytes, NdFogRect window, uint32_t neg) {
  NdTolRect w;
  if (!window.Empty()) w = {window.x0, window.y0, window.x1, window.y1};
  return NdTolCompare(a, b, width, height, row_bytes, row_bytes, NdTolFormat::kRgba16f, w, neg);
}
// gta4_quest_vrs_post bit 2: the O-FOG sample's fog took the post rate map (level >= 1, inner radius, map texel). A
// coarse live fog differs from the 1x1 reference outside the 1x1 disc by construction, so the cross-path comparison
// keeps the pixels the map shades 1x1 (quest_vrspost::FullRatePixel: the same texel rule as BuildRateMap) and the
// rest is reported on its own line. post.level 0: every pixel (today's comparison).
struct NdFogPostDisc {
  int level = 0;
  float inner = 0.0f;
  uint32_t texel = 0, width = 0, height = 0;
  bool outside = false;  // the predicate keeps the coarse pixels instead
  bool operator()(uint32_t x, uint32_t y) const {
    return quest_vrspost::FullRatePixel(x, y, width, height, texel, inner) != outside;
  }
};
// The sample's disc fits a width x height readback (level 0: no disc, always). A disc of another size cannot split
// the readback into the 1x1 disc and the coarse rest: NdFogOnSlotCompleted skips the sample (reason=post-size).
inline bool NdFogPostDiscFits(const NdFogPostDisc& disc, uint32_t width, uint32_t height) {
  return !disc.level || (disc.width == width && disc.height == height);
}
inline NdTolStats NdFogTolCompareDisc(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                                      size_t row_bytes, NdFogRect window, uint32_t neg, const NdFogPostDisc& disc) {
  if (!disc.level) return NdFogTolCompare(a, b, width, height, row_bytes, window, neg);
  NdTolRect w;
  if (!window.Empty()) w = {window.x0, window.y0, window.x1, window.y1};
  return NdTolCompareIf(a, b, width, height, row_bytes, row_bytes, NdTolFormat::kRgba16f, w, neg, disc);
}
inline NdTolVerdict NdFogTolVerdict(uint32_t alt, uint32_t neg, const NdTolStats& s) {
  return NdTolJudge(s, NdFogTolRole(alt, neg));
}

// ---- F1-edge (kNdFogEdge): the window clamp's push values ------------------------------------------------
// The fold variant with the clamp reads vec4 (lo_u, lo_v, hi_u, hi_v) at kNdFogEdgePushOffset and samples
// FClamp(uv, lo, hi). For an eye whose window is [x0, x1) x [y0, y1) in texels of the width x height image the
// tap reads (A, the same size as the fog's target), a side of the window inside the image gets the texel centre
// of the window's edge texel, moved inward:
//   lo_u = (x0 + 0.5 + kNdFogEdgeInset) / width     hi_u = (x1 - 0.5 - kNdFogEdgeInsetHi) / width   (v the same)
// so a bilinear footprint x = u * width - 0.5 reads texels of the window only (floor(x) >= x0, and the texel
// floor(x) + 1 <= x1 - 1 or weight 0 on a texel outside) under each sampler model of the host test: fp32 x, the
// weight frac(x) exact / rounded / truncated to 8 bits, or x itself snapped (rounded / truncated) to the 1/256
// sub-texel grid before floor (a snap of x1 - 1 - 2^-12 to x1 - 1 would put texel x1 into the footprint with
// weight 0, and 0 * Inf = NaN in a filter).
//   lo: 2^-12 texel (~3x the fp32 error of u * width at 1440 texels, 8.6e-5): every model floors to x0, the
//       weight of x0 + 1 is <= 2^-12 and 0 after any 8-bit rounding: an edge tap at the texel centre reads x0
//       alone (the old path's own value there);
//   hi: 1/256 texel: snapped to the nearest 1/256 the tap stays at <= x1 - 1 - 1/256, floor = x1 - 2, so texel
//       x1 is never in the footprint; the cost is a weight <= 1/256 on the inner neighbour x1 - 2 at the edge
//       texel (the clamped tap only; the taps sit left of the centre, the hi sides are not clamped there).
// A side at the image border, a degenerate axis (< 2 texels) and a frame without windows (whole eye; NdEyeDrawInfo
// without bit 2) get open bounds: FClamp(c, -3e38, 3e38) == c for every finite c, so the tap is value 5's bit for
// bit. A tap inside [lo, hi] is unchanged bit for bit too; the pixels whose tap (or whose quad's / coarse
// fragment's) reaches past it lie within kNdFogInteriorInset texels of a clamped side (NdFogInteriorRect).
inline constexpr float kNdFogEdgeInset = 1.0f / 4096.0f;
inline constexpr float kNdFogEdgeInsetHi = 1.0f / 256.0f;
inline constexpr float kNdFogEdgeOpen = 3.0e38f;
struct NdFogEdgeRect {
  uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
// A VkRect2D (offset may be negative) as texel bounds: [max(0, o), max(0, o + extent)) per axis (not max(0, o)
// + extent, which moved the far side out by |o|).
inline NdFogEdgeRect NdFogEdgeRectFromVk(int32_t ox, int32_t oy, uint32_t ew, uint32_t eh) {
  const auto lo = [](int32_t o) { return uint32_t(std::max<int64_t>(0, o)); };
  const auto hi = [](int32_t o, uint32_t e) {
    return uint32_t(std::min<int64_t>(std::max<int64_t>(0, int64_t(o) + int64_t(e)), int64_t(UINT32_MAX)));
  };
  return NdFogEdgeRect{lo(ox), lo(oy), hi(ox, ew), hi(oy, eh)};
}
// hi_shift: the hi side's offset from the edge texel's centre in texels (the fog: -kNdFogEdgeInsetHi).
inline void NdFogEdgeBoundsShift(bool windowed, const NdFogEdgeRect& r, uint32_t width, uint32_t height,
                                 double hi_shift, float out[4]) {
  out[0] = out[1] = -kNdFogEdgeOpen;
  out[2] = out[3] = kNdFogEdgeOpen;
  if (!windowed || !width || !height) return;
  const uint32_t x1 = r.x1 < width ? r.x1 : width, y1 = r.y1 < height ? r.y1 : height;
  const double inset = double(kNdFogEdgeInset);
  if (x1 >= r.x0 + 2) {
    if (r.x0 > 0) out[0] = float((double(r.x0) + 0.5 + inset) / double(width));
    if (x1 < width) out[2] = float((double(x1) - 0.5 + hi_shift) / double(width));
  }
  if (y1 >= r.y0 + 2) {
    if (r.y0 > 0) out[1] = float((double(r.y0) + 0.5 + inset) / double(height));
    if (y1 < height) out[3] = float((double(y1) - 0.5 + hi_shift) / double(height));
  }
}
inline void NdFogEdgeBounds(bool windowed, const NdFogEdgeRect& r, uint32_t width, uint32_t height, float out[4]) {
  NdFogEdgeBoundsShift(windowed, r, width, height, -double(kNdFogEdgeInsetHi), out);
}
// (f2fix) N1 F2's bounds: O-F2 judges the band EXACTLY (<= 1 code), so the hi side mirrors the lo side - the edge
// texel's centre + 2^-12: the footprint {x1 - 1: 1 - 2^-12, x1: 2^-12} reads x1 - 1 alone after any 8-bit weight
// rounding / 1/256 snap (as the legacy T4 does), where the fog's - 1/256 put a whole 8-bit step (1/256) on x1 - 2
// (the left eye's O-F2 band failure: its window is the only one with a clamped hi x side). The price is texel x1
// (outside the window) in the footprint at weight 0: a non-finite raw 813 texel there gives 0 * Inf = NaN, which
// HdrTap's sanitize then zeroes (the documented specials caveat).
// (f2fix) N1 F2's locator of a registered source (index & 3: stock early / late, override early / late). The stock
// XenosRecomp modules: the shared block (as on the device). The overrides as REGISTERED (after
// apply_ubo_constants: RewriteSpirvSharedConstantsToUbo moved the index loads into the shared block, the PSB locator
// found none - "no-image-load"): either form, strict.
inline NdFogFoldLocator N1F2FoldLocator(uint32_t index, uint32_t stage) {
  NdFogFoldLocator loc;
  const bool override_source = (index & 3u) >= 2u;
  loc.psb = override_source;
  loc.any_form = override_source;
  loc.strict = override_source;
  loc.byte_offset = 4u * stage;
  return loc;
}
inline constexpr double kN1F2EdgeShiftHi = 1.0 / 4096.0;
inline void N1F2EdgeBounds(bool windowed, const NdFogEdgeRect& r, uint32_t width, uint32_t height, float out[4]) {
  NdFogEdgeBoundsShift(windowed, r, width, height, kN1F2EdgeShiftHi, out);
}

// ---- the O-FOG interior arm (kNdFogAltInterior) ----------------------------------------
// The window of the comparison: `window` (the eye's, as NdFogCompare's; empty = the whole image) narrowed by
// kNdFogInteriorInset texels on every side NdFogEdgeBounds clamps (inside the image, axis >= 2 texels). 4 covers
// the clamped edge texel, its 2 x 2 quad (implicit LOD from the clamped coordinate's derivatives) and a coarse
// fragment of up to 4 x 4 (VRS) straddling the side. Sides at the image border stay (open bounds: compared).
// An axis too narrow to keep anything inside is left empty (x1 == x0: nothing compared there).
inline constexpr uint32_t kNdFogInteriorInset = 4;
inline NdFogRect NdFogInteriorRect(NdFogRect window, uint32_t width, uint32_t height) {
  if (window.Empty()) return window;  // (whole image: nothing clamped)
  NdFogRect r = window;
  r.x1 = r.x1 > width ? width : r.x1;
  r.y1 = r.y1 > height ? height : r.y1;
  if (r.Empty()) return r;
  const NdFogRect c = r;
  const auto narrow = [](uint32_t a0, uint32_t a1, uint32_t size, uint32_t* n0, uint32_t* n1) {
    if (a1 < a0 + 2) return;  // (degenerate axis: open bounds, not narrowed)
    if (a0 > 0) *n0 = a0 + kNdFogInteriorInset;
    if (a1 < size) *n1 = a1 > kNdFogInteriorInset ? a1 - kNdFogInteriorInset : 0;
    if (*n1 < *n0) *n1 = *n0;
  };
  narrow(c.x0, c.x1, width, &r.x0, &r.x1);
  narrow(c.y0, c.y1, height, &r.y0, &r.y1);
  return r;
}
// The band = window minus interior (the clamped edge texels and their neighbours): pixels compared, differing, and new
// fp16 specials - a channel Inf / NaN in A (the clamped fold) where B (the unclamped fold) has none in that pixel
// (the clamp must never create one; B reading the undefined texel outside the window may have its own).
struct NdFogStrip {
  uint64_t px = 0, diff = 0, new_specials = 0;
  uint32_t bx0 = UINT32_MAX, by0 = UINT32_MAX, bx1 = 0, by1 = 0;  // bbox of the band's differences
};
inline NdFogStrip NdFogStripCompare(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                                    size_t row_bytes, NdFogRect window, const NdFogRect& interior) {
  NdFogStrip s;
  if (!a || !b || !width || !height || row_bytes < size_t(width) * 8 || window.Empty()) return s;
  window.x1 = window.x1 > width ? width : window.x1;
  window.y1 = window.y1 > height ? height : window.y1;
  const auto special = [](const uint8_t* p) {
    for (int c = 0; c < 4; ++c) {
      uint16_t h;
      std::memcpy(&h, p + 2 * c, 2);
      if ((h & 0x7C00u) == 0x7C00u) return true;
    }
    return false;
  };
  for (uint32_t y = window.y0; y < window.y1; ++y) {
    const bool row_inner = y >= interior.y0 && y < interior.y1;
    for (uint32_t x = window.x0; x < window.x1; ++x) {
      if (row_inner && x >= interior.x0 && x < interior.x1) {
        x = interior.x1 - 1;  // (skip the interior of this row)
        continue;
      }
      ++s.px;
      const uint8_t* pa = a + size_t(y) * row_bytes + size_t(x) * 8;
      const uint8_t* pb = b + size_t(y) * row_bytes + size_t(x) * 8;
      if (std::memcmp(pa, pb, 8) == 0) continue;
      ++s.diff;
      if (special(pa) && !special(pb)) ++s.new_specials;
      s.bx0 = x < s.bx0 ? x : s.bx0;
      s.by0 = y < s.by0 ? y : s.by0;
      s.bx1 = x + 1 > s.bx1 ? x + 1 : s.bx1;
      s.by1 = y + 1 > s.by1 ? y + 1 : s.by1;
    }
  }
  return s;
}
