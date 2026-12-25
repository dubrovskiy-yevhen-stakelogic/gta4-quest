// Barrier census and the VERTEX-drop CEILING (diagnostic). Pure logic, std only: Vulkan values as numbers
// (stereo_tape.cpp static_asserts them against vulkan_core.h). Host tests: quest/gbar/tests/gbar_test.cpp
// (run_gbar_tests.sh).
//
// What is built: (1) GbarToday - the golden table of today's layout helpers of graphics_system.cpp
// (ColorImageLayoutSynchronization / DepthImageLayoutSynchronization / ImageLayoutSynchronization); the renderer
// compares it with the real helpers once when the census is armed and logs the verdict. (2) GbarClassify - the
// census of one vkCmdPipelineBarrier call. (3) GbarCeiling - value 2 of gta4_quest_bar_narrow, a DIAGNOSTIC
// CEILING that breaks synchronisation on purpose: VERTEX_SHADER leaves dstStageMask of an image-only call whose
// barriers all go to SHADER_READ_ONLY_OPTIMAL with shader-read / depth-read access only. Vertex texture fetch
// exists in this game: value 2 may break the picture and is never a default.
// NOT built: value 1 (exact narrowing by the frame's VS-reader summary S) - only if the ceiling shows a gain
// above noise.
#pragma once

#include <cstdint>

#ifndef GBAR_MUTANT  // host tests only (quest/gbar/tests/run_gbar_tests.sh); 0 in every build
#define GBAR_MUTANT 0
#endif

namespace quest_gbar {

// ---- Vulkan values (std only) ----------------------------------------------------------------------
inline constexpr uint32_t kVkLayoutUndefined = 0, kVkLayoutGeneral = 1, kVkLayoutColorAtt = 2,
                          kVkLayoutDsAtt = 3, kVkLayoutDsRead = 4, kVkLayoutShaderRead = 5,
                          kVkLayoutTransferSrc = 6, kVkLayoutTransferDst = 7;
inline constexpr uint32_t kVkStageTop = 0x1u, kVkStageVertex = 0x8u, kVkStageFragment = 0x80u,
                          kVkStageEarly = 0x100u, kVkStageLate = 0x200u, kVkStageCao = 0x400u,
                          kVkStageCompute = 0x800u, kVkStageTransfer = 0x1000u, kVkStageAll = 0x10000u;
inline constexpr uint32_t kVkAccessShaderRead = 0x20u, kVkAccessColorRead = 0x80u, kVkAccessColorWrite = 0x100u,
                          kVkAccessDsRead = 0x200u, kVkAccessDsWrite = 0x400u, kVkAccessTransferRead = 0x800u,
                          kVkAccessTransferWrite = 0x1000u, kVkAccessMemoryRead = 0x8000u,
                          kVkAccessMemoryWrite = 0x10000u;
inline constexpr uint32_t kVkAspectColor = 0x1u, kVkAspectDepth = 0x2u, kVkAspectStencil = 0x4u;

// ---- today's helpers (golden table) -----------------------------------------------------------------
struct Sync {
  uint32_t access = 0;
  uint32_t stages = kVkStageTop;
};
inline constexpr bool operator==(const Sync& a, const Sync& b) {
  return a.access == b.access && a.stages == b.stages;
}
// = ImageLayoutSynchronization(layout, aspect) of graphics_system.cpp.
inline constexpr Sync GbarToday(uint32_t layout, uint32_t aspect) {
  const bool ds = (aspect & (kVkAspectDepth | kVkAspectStencil)) != 0;
  switch (layout) {
    case kVkLayoutUndefined: return Sync{};
    case kVkLayoutShaderRead:
      return ds ? Sync{kVkAccessShaderRead | kVkAccessDsRead,
                       kVkStageVertex | kVkStageFragment | kVkStageEarly | kVkStageLate}
                : Sync{kVkAccessShaderRead, (GBAR_MUTANT == 1 ? 0u : kVkStageVertex) | kVkStageFragment};
    case kVkLayoutDsRead:
      if (ds) return Sync{kVkAccessShaderRead | kVkAccessDsRead,
                          kVkStageVertex | kVkStageFragment | kVkStageEarly | kVkStageLate};
      break;
    case kVkLayoutColorAtt:
      if (!ds) return Sync{kVkAccessColorRead | kVkAccessColorWrite, kVkStageCao};
      break;
    case kVkLayoutDsAtt:
      if (ds) return Sync{kVkAccessDsRead | kVkAccessDsWrite, kVkStageEarly | kVkStageLate};
      break;
    case kVkLayoutTransferSrc: return Sync{kVkAccessTransferRead, kVkStageTransfer};
    case kVkLayoutTransferDst: return Sync{kVkAccessTransferWrite, kVkStageTransfer};
    default: break;
  }
  return Sync{kVkAccessMemoryRead | kVkAccessMemoryWrite, kVkStageAll};
}
// The layouts the renderer check compares (both aspects).
inline constexpr uint32_t kGbarCheckLayouts[] = {kVkLayoutUndefined, kVkLayoutGeneral,     kVkLayoutColorAtt,
                                                 kVkLayoutDsAtt,     kVkLayoutDsRead,      kVkLayoutShaderRead,
                                                 kVkLayoutTransferSrc, kVkLayoutTransferDst};

// ---- sites (main file call sites tagged one-shot before the call) ----------------------------
enum Site : uint8_t {
  kSiteOther = 0,   // untagged: every other place of graphics_system.cpp and all quest/* modules
  kSiteRrEnd,       // R1: RecordResolve, the destination to shader-read
  kSiteRrSwap,      // R1: the resolve swap's destination to shader-read
  kSiteRconvEnd,    // R1: RecordResolveConversion, the destinations to shader-read
  kSiteDepthPub,    // R2: depth / packed publications (list)
  kSiteUpload,      // R3: texture uploads
  kSitePresent,     // R4: back to shader-read after present
  kSiteRrDepth,     // EXACT-R0-RENAME (quest/rr/rr.inc): the depth rename's barrier (census only)
  kSiteCount
};
inline constexpr const char* kSiteNames[kSiteCount] = {"other", "rr_end", "rr_swap", "rconv_end",
                                                       "depth_pub", "upload", "present", "rr_depth"};

// ---- census + ceiling of one call ---------------------------------------------------------------------
enum CeilWhy : uint8_t {
  kCeilDropped = 0,    // value 2 drops VERTEX here
  kCeilNoVertex,       // dstStageMask has no VERTEX_SHADER: nothing to drop
  kCeilEmpty,          // no image barrier
  kCeilNotImageOnly,   // memory or buffer barriers in the call (e.g. UNIFORM_READ for a VS): untouched
  kCeilNotAllSr,       // an image barrier not to SHADER_READ_ONLY_OPTIMAL
  kCeilAccess,         // a dstAccessMask outside SHADER_READ | DEPTH_STENCIL_ATTACHMENT_READ
  kCeilNoStageLeft,    // the remaining stages would not cover the access (validity)
  kCeilWhyCount
};
inline constexpr const char* kCeilWhyNames[kCeilWhyCount] = {"dropped", "novertex", "empty", "notimageonly",
                                                             "notallsr", "access", "nostageleft"};
struct CeilResult {
  uint32_t dst = 0;           // the dstStageMask to record (== input unless kCeilDropped)
  CeilWhy why = kCeilNoVertex;
};
// One image barrier as the ceiling / census see it.
struct ImgView {
  uint32_t new_layout = 0;
  uint32_t dst_access = 0;
};
// at(i) -> ImgView for i < image_count.
template <typename At>
inline CeilResult GbarCeiling(uint32_t dst, uint32_t memory_count, uint32_t buffer_count, uint32_t image_count,
                              At at) {
  CeilResult r;
  r.dst = dst;
  if (!(dst & kVkStageVertex)) { r.why = kCeilNoVertex; return r; }
  if (!image_count) { r.why = kCeilEmpty; return r; }
  if ((memory_count || buffer_count) && GBAR_MUTANT != 2) { r.why = kCeilNotImageOnly; return r; }
  uint32_t access = 0;
  for (uint32_t i = 0; i < image_count; ++i) {
    const ImgView v = at(i);
    if (v.new_layout != kVkLayoutShaderRead && GBAR_MUTANT != 3) { r.why = kCeilNotAllSr; return r; }
    const uint32_t allowed = kVkAccessShaderRead | kVkAccessDsRead | (GBAR_MUTANT == 26 ? kVkAccessDsWrite : 0u);
    if ((v.dst_access & ~allowed) && GBAR_MUTANT != 4) { r.why = kCeilAccess; return r; }
    if (GBAR_MUTANT == 27) access = v.dst_access;  // (mutant: the last barrier's access only)
    else access |= v.dst_access;
  }
  const uint32_t left = dst & ~kVkStageVertex;
  if (GBAR_MUTANT != 16 && ((!left && GBAR_MUTANT != 25) || ((access & kVkAccessShaderRead) && !(left & kVkStageFragment)) ||
      ((access & kVkAccessDsRead) && !(left & (kVkStageEarly | kVkStageLate))))) {
    r.why = kCeilNoStageLeft;
    return r;
  }
  r.dst = left;
  r.why = kCeilDropped;
  return r;
}

// Census counters (cumulative, read by the renderer's 120-frame line as deltas).
enum Count : uint32_t {
  kCCalls = 0,     // vkCmdPipelineBarrier calls seen by the wrapper while the census or the ceiling is on
  kCImg,           // image barriers in them
  kCToSr,          // image barriers to SHADER_READ_ONLY_OPTIMAL
  kCToSrVtx,       // ... in a call whose dstStageMask has VERTEX_SHADER
  kCCeilCalls,     // calls whose VERTEX was dropped (value 2 only)
  kCCeilImg,       // image barriers in those calls
  kCCeilKept,      // calls with a to_sr_vtx barrier that the ceiling rule kept (any CeilWhy but Dropped)
  kCTwinCalls,     // calls whose barriers were repeated on right-eye twins
  kCCeilWouldCalls,  // calls the ceiling rule WOULD drop VERTEX from (why == Dropped), in every mode (census)
  kCCeilWouldImg,    // image barriers in them
  kCKeptWhyBase,     // + CeilWhy: kept calls (kCCeilKept) by the ceiling rule's reason
  kCSiteBase = kCKeptWhyBase + uint32_t(kCeilWhyCount),  // + Site: to_sr_vtx image barriers by tagged site
  kCCount = kCSiteBase + uint32_t(kSiteCount)
};
static_assert(kCSiteBase == kCKeptWhyBase + uint32_t(kCeilWhyCount) && kCCount == kCSiteBase + uint32_t(kSiteCount));
// Census of one call (the renderer counters add these).
struct CallCensus {
  uint32_t img = 0, to_sr = 0, to_sr_vtx = 0;
};
template <typename At>
inline CallCensus GbarClassify(uint32_t dst, uint32_t image_count, At at) {
  CallCensus c;
  c.img = image_count;
  for (uint32_t i = 0; i < image_count; ++i) {
    if (at(i).new_layout != kVkLayoutShaderRead) continue;
    ++c.to_sr;
    if (dst & kVkStageVertex) ++c.to_sr_vtx;
  }
  return c;
}

// gta4_quest_bar_narrow as the layer runs it: 0 today, 2 the ceiling; 1 (not built) runs as 0.
inline constexpr uint32_t GbarEffectiveMode(uint32_t cvar) { return cvar == 2 ? 2u : 0u; }
// The one decision of the stereo layer (stereo_tape.cpp GbarBarrier): the recorded dstStageMask is the ceiling's
// only when the effective mode (low byte of the layer's bits) is 2 AND the rule drops VERTEX; the census bit (0x100)
// alone never changes the call.
inline constexpr bool GbarApply(uint32_t bits, CeilWhy why) {
  return ((bits & 0xFFu) == 2u || (GBAR_MUTANT == 28 && (bits & 0x100u))) && why == kCeilDropped;
}

}  // namespace quest_gbar
