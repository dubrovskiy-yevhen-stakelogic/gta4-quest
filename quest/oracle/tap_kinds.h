// Call kinds of the O5 tap's L1 stream (quest/oracle/cmd_tap.*). A slice keeps, besides its L1
// digest, one L1 sub-digest and one event count per kind, so a comparison can say WHICH kinds of
// calls differ: the R11 criterion "L1 differs only by the expected call types" (e.g. only vkCmdSet*
// for K6, only vkCmdBindIndexBuffer for K11) with L2 = L2s = 0. Std-only (included by cmd_tap.h).
#pragma once

#include <cstdint>

namespace quest_oracle {

enum TapKind : uint8_t {
  kTapKindScope,     // begin / end rendering or render pass
  kTapKindPipeline,  // vkCmdBindPipeline
  kTapKindSets,      // vkCmdBindDescriptorSets
  kTapKindVertex,    // vkCmdBindVertexBuffers
  kTapKindIndex,     // vkCmdBindIndexBuffer
  kTapKindPush,      // vkCmdPushConstants
  kTapKindDynamic,   // viewport, scissor, stencil compare / write / reference, depth bias, blend
  kTapKindDraw,      // vkCmdDraw / vkCmdDrawIndexed
  kTapKindBarrier,   // vkCmdPipelineBarrier
  kTapKindTransfer,  // clears, copies, blits, resolves, fills
  kTapKindDispatch,  // vkCmdDispatch
  kTapKindOther,
  kTapKindCount
};
inline constexpr const char* kTapKindNames[kTapKindCount] = {
    "scope", "pipeline", "sets", "vertex", "index", "push", "dynamic", "draw", "barrier", "transfer",
    "dispatch", "other"};
constexpr uint32_t TapKindBit(TapKind k) { return 1u << uint32_t(k); }

// The tap's op codes (cmd_tap.cpp enum Op; static_asserts there keep the two in step).
enum TapOpCode : uint32_t {
  kTapOpBeginRendering = 1, kTapOpEndRendering, kTapOpBeginRenderPass, kTapOpEndRenderPass,
  kTapOpBindPipeline, kTapOpBindDescriptorSets, kTapOpBindVertexBuffers, kTapOpBindIndexBuffer,
  kTapOpPushConstants, kTapOpSetViewport, kTapOpSetScissor, kTapOpStencilCompare,
  kTapOpStencilWrite, kTapOpStencilRef, kTapOpDepthBias, kTapOpBlend, kTapOpDraw,
  kTapOpDrawIndexed, kTapOpClearAttachments, kTapOpBarrier, kTapOpCopyImage, kTapOpBlitImage,
  kTapOpResolveImage, kTapOpClearColorImage, kTapOpClearDepthStencilImage,
  kTapOpCopyBufferToImage, kTapOpCopyImageToBuffer, kTapOpCopyBuffer, kTapOpFillBuffer,
  kTapOpDispatch,
};

constexpr TapKind TapKindOfOp(uint32_t op) {
  switch (op) {
    case kTapOpBeginRendering:
    case kTapOpEndRendering:
    case kTapOpBeginRenderPass:
    case kTapOpEndRenderPass:
      return kTapKindScope;
    case kTapOpBindPipeline:
      return kTapKindPipeline;
    case kTapOpBindDescriptorSets:
      return kTapKindSets;
    case kTapOpBindVertexBuffers:
      return kTapKindVertex;
    case kTapOpBindIndexBuffer:
      return kTapKindIndex;
    case kTapOpPushConstants:
      return kTapKindPush;
    case kTapOpSetViewport:
    case kTapOpSetScissor:
    case kTapOpStencilCompare:
    case kTapOpStencilWrite:
    case kTapOpStencilRef:
    case kTapOpDepthBias:
    case kTapOpBlend:
      return kTapKindDynamic;
    case kTapOpDraw:
    case kTapOpDrawIndexed:
      return kTapKindDraw;
    case kTapOpBarrier:
      return kTapKindBarrier;
    case kTapOpClearAttachments:
    case kTapOpCopyImage:
    case kTapOpBlitImage:
    case kTapOpResolveImage:
    case kTapOpClearColorImage:
    case kTapOpClearDepthStencilImage:
    case kTapOpCopyBufferToImage:
    case kTapOpCopyImageToBuffer:
    case kTapOpCopyBuffer:
    case kTapOpFillBuffer:
      return kTapKindTransfer;
    case kTapOpDispatch:
      return kTapKindDispatch;
    default:
      return kTapKindOther;
  }
}

// Order-sensitive mix of the per-kind sub-digests (independent of the tap's own L1 mixer).
constexpr uint64_t TapKindMix(uint64_t h, uint64_t v) {
  uint64_t x = (h ^ 0x9E3779B97F4A7C15ull) + v * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}
// One L1 event (op, its canonical hash) into the per-kind sub-digests of a slice.
inline void TapKindAdd(uint64_t (&l1k)[kTapKindCount], uint32_t (&evk)[kTapKindCount], uint32_t op,
                       uint64_t event_hash) {
  const TapKind k = TapKindOfOp(op);
  l1k[k] = TapKindMix(l1k[k], event_hash ^ (uint64_t(op) << 56));
  ++evk[k];
}

}  // namespace quest_oracle
