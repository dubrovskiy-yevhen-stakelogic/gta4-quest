// The std-only parts of the A-full live path in the sun shadow scope (gta4_quest_nd_sh bit 8,
// quest/deferred/nd_af_shadow.inc): the per-draw admission (class K of 4.1 on the atlas target, no PS),
// the position-only ("compact") block span, the shadow block budget, the O-SH window state machine and
// verdict.
// Host test: tests/nd_af_shadow_tests.cpp (bash quest/deferred/tests/run_af_shadow_tests.sh).
// Included at global scope by the host test and inside rex::graphics::gta4_native by nd_af_block.inc /
// nd_af_shadow.inc (std only, no Vulkan, no renderer type).
#pragma once

#include <cstddef>
#include <cstdint>

// gta4_quest_nd_sh bit 8 (SH3); the A-full family bit the shadow families carry
// (gta4_quest_nd_runs_family bit 3, implied by gta4_quest_nd_sh bit 8); the lean bits a shadow run needs
// (head issue 64, worker lite 128, recorder lite 256: the CPU gate; neutrality holds only with the lite
// bits: without them the shadow scope is never admitted).
constexpr uint32_t kNdShBitAfull = 8;
constexpr uint32_t kNdAfFamilyShadow = 8;
constexpr uint32_t kNdAfShLeanNeeded = 64u | 128u | 256u;

// The class of an A-full run (feed nd_af_block.inc, look-ahead nd_af_runs.inc): a run never mixes
// classes (the G-buffer and the shadow atlas have different targets anyway: NdRunLinkFail item 1).
enum : uint8_t { kNdAfRunNone = 0, kNdAfRunGbuf = 1, kNdAfRunShadow = 2 };

// (SH3 fix) The af-sh diagnostics of why a shadow run does or does not open
// (Gta4NativeGraphicsSystem::NdAfShNoteDiag(kind, why)):
//   fam=  the A-full X family of every admitted atlas draw (feed facts: the family-proxy refusal of
//         nd_masks.inc NdFactsOf, or afx_ok / afx_<NdAfxRefuse> when the proxy passed);
//   link= why the feed's shadow run ended at an admitted atlas draw (nd_masks.inc NdRunLinkFail);
//   stop= the look-ahead's stop at a shadow head (nd_af_runs.inc kNdAfStop*), pred= heads with n >= 2;
//   open= the live open at a predicted shadow head (0 opened, else nd_af_member.inc kNdAfCut*).
enum : uint8_t { kNdShDiagFacts, kNdShDiagLink, kNdShDiagStop, kNdShDiagPred, kNdShDiagOpen, kNdShDiagCount };

// Why a draw of the atlas is not admitted (af-sh line why=).
enum NdShWhy : uint8_t {
  kNdShOk,
  kNdShTarget,        // not the atlas: a colour attachment, no depth-stencil with stencil, not square >= 512
  kNdShPs,            // a pixel shader (alpha cut-out draws: old path in SH3)
  kNdShDepth,         // depth test / write off, or not GEQUAL / GREATER (4.1 item 2)
  kNdShStencilFront,  // the front (CW) side may write stencil and is not culled (a cascade quad)
  kNdShStencilBack,   // the back (CCW) side may write stencil and is not culled
  kNdShCull,          // an invalid cull mode (DecodeNativeCullRasterState kInvalid)
  kNdShWhyCount
};
constexpr const char* kNdShWhyNames[kNdShWhyCount] = {"ok", "target", "ps", "depth", "stencil_f", "stencil_b", "cull"};

// The fixed-function fields 4.1 reads (NativeFixedFunctionState, copied by NdShStateOf).
struct NdShDrawState {
  uint32_t depth_enable = 0, depth_write_enable = 0, depth_function = 0;
  uint32_t stencil_enable = 0, two_sided_stencil = 0;
  uint32_t stencil_fail = 0, stencil_depth_fail = 0, stencil_pass = 0, stencil_write_mask = 0;
  uint32_t ccw_stencil_fail = 0, ccw_stencil_depth_fail = 0, ccw_stencil_pass = 0, back_stencil_write_mask = 0;
  uint32_t cull_mode = 0;
};

template <typename Fixed>
NdShDrawState NdShStateOf(const Fixed& f) {
  NdShDrawState s;
  s.depth_enable = f.depth_enable;
  s.depth_write_enable = f.depth_write_enable;
  s.depth_function = f.depth_function;
  s.stencil_enable = f.stencil_enable;
  s.two_sided_stencil = f.two_sided_stencil;
  s.stencil_fail = f.stencil_fail;
  s.stencil_depth_fail = f.stencil_depth_fail;
  s.stencil_pass = f.stencil_pass;
  s.stencil_write_mask = f.stencil_write_mask;
  s.ccw_stencil_fail = f.ccw_stencil_fail;
  s.ccw_stencil_depth_fail = f.ccw_stencil_depth_fail;
  s.ccw_stencil_pass = f.ccw_stencil_pass;
  s.back_stencil_write_mask = f.back_stencil_write_mask;
  s.cull_mode = f.cull_mode;
  return s;
}

// Class K of 4.1 for one draw of the atlas (title order merging needs none of it -- A-full keeps the
// primitive order -- but SH3 admits only the occluders: depth-only GEQUAL / GREATER with write, stencil
// unchanged on every side that is not culled; quads (REPLACE) and PS draws stay on the old path and end
// the run). The cull decode is native_fixed_function_policy.h DecodeNativeCullRasterState (0 none, 1
// front, 2 back, 4..6 the same with a clockwise front face, else invalid); the pipeline's front face
// uses the stencil_* ops, the back face the ccw_* ops when two-sided (else the front ops), the stock
// GetOrCreatePipeline mapping. Xenos compare 4 = GREATER, 6 = GEQUAL; stencil op 0 = KEEP.
inline uint8_t NdShClassK(const NdShDrawState& s, bool has_ps, bool atlas_target) {
  if (!atlas_target) return kNdShTarget;
  if (has_ps) return kNdShPs;
  if (!s.depth_enable || !s.depth_write_enable || (s.depth_function != 4 && s.depth_function != 6))
    return kNdShDepth;
  const uint32_t cull = s.cull_mode;
  if (cull != 0 && cull != 1 && cull != 2 && cull != 4 && cull != 5 && cull != 6) return kNdShCull;
  if (!s.stencil_enable) return kNdShOk;
  const uint32_t face = cull & 3u;  // 0 none, 1 front culled, 2 back culled
  const bool masks_zero = s.stencil_write_mask == 0 && s.back_stencil_write_mask == 0;
  const bool front_keep =
      (s.stencil_fail == 0 && s.stencil_depth_fail == 0 && s.stencil_pass == 0) || s.stencil_write_mask == 0;
  const bool back_two = s.two_sided_stencil != 0;
  const bool back_keep = masks_zero || (back_two ? (s.ccw_stencil_fail == 0 && s.ccw_stencil_depth_fail == 0 &&
                                                    s.ccw_stencil_pass == 0)
                                                 : (s.stencil_fail == 0 && s.stencil_depth_fail == 0 &&
                                                    s.stencil_pass == 0));
  if (face != 1 && !front_keep) return kNdShStencilFront;
  if (face != 2 && !back_keep) return kNdShStencilBack;
  return kNdShOk;
}

// The atlas target test of the recorder (graphics_system.cpp shadow_map_targets: colour 0 of zero
// width, a depth surface, square and >= 512) plus what a merged depth-only draw needs: no colour
// attachment and a depth-stencil attachment with a stencil aspect (the segments carry the stencil).
inline bool NdShAtlasTarget(uint32_t color0_width, uint32_t depth_handle, uint32_t depth_width,
                            uint32_t depth_height, uint32_t color_attachment_mask, bool ds_active,
                            bool ds_stencil) {
  return color0_width == 0 && depth_handle && depth_width >= 512 && depth_width == depth_height &&
         color_attachment_mask == 0 && ds_active && ds_stencil;
}

// ---- position-only ("compact") blocks ----
// A member's block normally copies whole vertices (stride bytes). A shadow member keeps only the bytes
// its pipeline's vertex attributes on the member stream read: the 4-byte aligned hull [off, off + span)
// of every attribute's [offset, offset + size). The member pipeline then reads the block with binding
// stride `span` and attribute offsets `offset - off` (nd_af_member.inc NdAfMemberPipelineInfo): every
// attribute fetch reads the very bytes the stock fetch reads from the source (exact by construction).
// The block builder copies `span / 4` words of each vertex from source stride `stride / 4`
// (nd_af_block.comp, NdAfGpuJob::src_stride_words). Not compact: no attribute, an unaligned stride, the hull past
// the stride, or nothing to save.
struct NdShSpan {
  bool compact = false;
  uint32_t off = 0, span = 0;
};
inline NdShSpan NdShSpanOf(const uint32_t* offsets, const uint32_t* sizes, size_t n, uint32_t stride) {
  NdShSpan out;
  if (!n || !stride || stride % 4) return out;
  uint64_t lo = UINT64_MAX, hi = 0;
  for (size_t i = 0; i < n; ++i) {
    if (!sizes[i]) return out;
    lo = offsets[i] < lo ? offsets[i] : lo;
    const uint64_t end = uint64_t(offsets[i]) + sizes[i];
    hi = end > hi ? end : hi;
  }
  const uint64_t off = lo & ~uint64_t(3), end = (hi + 3) & ~uint64_t(3);
  if (end > stride || end <= off) return out;
  const uint64_t span = end - off;
  if (span >= stride) return out;
  out.compact = true;
  out.off = uint32_t(off);
  out.span = uint32_t(span);
  return out;
}
// The member-key tag of a compact member (mixed into NdAfMemberKeyOf's key by the feed and the head
// proof alike): a compact block and a whole-vertex block of the same draw never share a key.
inline uint64_t NdShSpanKeyTag(const NdShSpan& s) {
  return 0x5C5A000000000000ull | uint64_t(s.off & 0xFFFFu) << 16 | uint64_t(s.span & 0xFFFFu);
}

// ---- shadow block budget (gta4_quest_sh_block_cache_mb 0 = 24, _build_mb 0 = 2) ----
// The bytes a shadow run may build now: the global frame budget, the shadow frame budget, nothing once
// the shadow-resident bytes reached the shadow cache cap (old shadow blocks stay until the shared LRU
// evicts them; no new one is built). The G-buffer keeps its own budget minus what shadow runs built.
inline uint64_t NdShBudget(uint64_t global_left, uint64_t sh_frame_left, uint64_t sh_resident, uint64_t sh_cap) {
  if (sh_resident >= sh_cap) return 0;
  return global_left < sh_frame_left ? global_left : sh_frame_left;
}

// ---- O-SH ----
// The window state machine of a sample frame (recorder, per command, after the window skips):
//   armed    -> S at the first draw into the atlas (the caller ends the open scope: the window's leading
//               clear is applied; the real atlas is copied to the twin T_B; the S draw is the first entry);
//   in block -> every draw into the same atlas surface is an entry; render phase markers pass;
//   V        -> the first other command (the 0->13 resolve, another target's draw, a clear ...): the
//               caller ends the scope (an open merged run is issued first), the real atlas is copied to
//               T_A, the entries are recorded again by the old path into T_B, T_A and T_B are compared.
enum class NdShPhase : uint8_t { kIdle, kArmed, kInBlock, kDone };
enum : uint8_t { kNdShStepNone, kNdShStepS, kNdShStepMember, kNdShStepV };
inline uint8_t NdShStep(NdShPhase& phase, bool draw, bool atlas_draw, bool same_surface, bool marker) {
  if (phase == NdShPhase::kArmed) {
    if (draw && atlas_draw) {
      phase = NdShPhase::kInBlock;
      return kNdShStepS;
    }
    return kNdShStepNone;
  }
  if (phase != NdShPhase::kInBlock) return kNdShStepNone;
  if (draw && atlas_draw && same_surface) return kNdShStepMember;
  if (!draw && marker) return kNdShStepNone;
  phase = NdShPhase::kDone;
  return kNdShStepV;
}

// Why a sample does not count (nullptr: it is a sample). alt 0 = identity (A and B the old path; a live
// shadow member in A is a harness error), 2 = A-full SH3 live (A = the visible live path).
inline const char* NdShSkipReason(uint32_t alt, uint32_t entries, uint32_t replay_failed,
                                  uint64_t live_members_in_block, uint64_t live_members_in_b) {
  if (!entries) return "no-draws";
  if (replay_failed) return "replay-failed";
  if (live_members_in_b) return "in-b";  // B took the live path: A and B the same path (blind)
  if (alt == 0 && live_members_in_block) return "live-in-identity";
  if (alt != 0 && !live_members_in_block) return "vacuous";  // A drew the block the old way too
  return nullptr;
}

enum : uint8_t { kNdShPass, kNdShDiff, kNdShInvalid };
constexpr const char* kNdShVerdictNames[3] = {"PASS", "DIFF", "INVALID"};
// Exact needs the whole atlas compared (a dispatch that did not run leaves zero counters, which must
// not read as a match).
inline uint8_t NdShVerdictOf(uint32_t px_compared, uint32_t px_expected, uint32_t diff_depth,
                             uint32_t diff_stencil) {
  if (px_compared != px_expected || !px_expected) return kNdShInvalid;
  return diff_depth || diff_stencil ? kNdShDiff : kNdShPass;
}
