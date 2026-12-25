// HUDSYS: the pure part of the small-pass Direct trigger - which eye scope takes the geom draw (stereo_tape.cpp
// ndsys, gta4_quest_hud_sysmem). Only std. Host test: quest/stereo/tests/hud_sysmem_tests.cpp
// (run_hud_sysmem_tests.sh).
//
// The trigger is the one: one no-op draw with a pass-through geometry shader right before the scope's end moves the
// Adreno 740 driver from HwBinning to Direct for the whole render pass (bench gbsys_bench `geom`, bit-exact; the
// G-buffer in the game: Direct, O-G oracle byte-exact both eyes). Here it is offered to the two small colour-only
// eye passes that still bin (trace, logs/gpu4):
//   kind 1 (bit 1): one R8G8B8A8_UNORM colour attachment, no depth / stencil - the HUD T6 into E (gta_im, 25-92
//                   draws steady, 500-1100 while the game shows text; 3 bins of 1440x544);
//   kind 2 (bit 2): one R16G16B16A16_SFLOAT colour attachment, no depth / stencil - the night light pass
//                   deferred_lighting ps16 / ps17 on 813 (S5, ~34-36 draws; 6 bins of 768x512).
// The other scopes of those shapes are 1-draw full-screen passes the driver already runs Direct (T4 into E, the
// P1P2 copy, the fog S3, T1, S4 ps22): the draw-count floor kMinDraws keeps them stock (no GS bind there at all).
#pragma once

#include <cstdint>

namespace quest_hudsys {

// gta4_quest_hud_sysmem bits.
enum : uint32_t { kBitRgba8 = 1u, kBitRgba16f = 2u, kBitLeftOnly = 4u, kKnown = 7u };
// Vulkan formats (vulkan_core.h values; the header stays Vulkan-free for the host test).
constexpr uint32_t kFmtRgba8Unorm = 37u;    // VK_FORMAT_R8G8B8A8_UNORM
constexpr uint32_t kFmtRgba16Sfloat = 97u;  // VK_FORMAT_R16G16B16A16_SFLOAT
// A scope takes the draw only with at least this many draws of its own (the steady HUD has 25-92, ps16 / ps17
// 34-36; the full-screen copies and post passes 1).
constexpr uint32_t kMinDraws = 4;

// The begin facts of one eye scope (WBeginRendering, under the stereo layer's g_mutex for the view / image part).
struct ScopeFacts {
  uint32_t color_count = 0;
  bool color_view = false;      // pColorAttachments[0].imageView != null
  bool color_resolve = false;   // a resolve on attachment 0 (resolveMode != NONE or resolveImageView != null)
  bool depth_view = false;      // pDepthAttachment && pDepthAttachment->imageView
  bool stencil_view = false;    // pStencilAttachment && pStencilAttachment->imageView
  uint32_t view_mask = 0;       // VkRenderingInfo::viewMask
  uint32_t layer_count = 1;     // VkRenderingInfo::layerCount
  bool view_known = false;      // the colour view (and its image) is in the layer's maps
  uint32_t view_format = 0;     // the colour VIEW's format (the pipeline's rendering format must equal it)
  bool layered = false;         // the image is a layered (multiview) image
};

// Cheap pre-filter without the lock: one colour attachment, nothing else.
inline bool PreShape(const ScopeFacts& f) {
  return f.color_count == 1 && f.color_view && !f.color_resolve && !f.depth_view && !f.stencil_view &&
         f.view_mask == 0 && f.layer_count == 1;
}

// The kind of the scope under `bits` (0: not a small-pass scope of an enabled kind -> the stock path).
inline uint32_t KindOf(const ScopeFacts& f, uint32_t bits) {
  if (!(bits & (kBitRgba8 | kBitRgba16f)) || !PreShape(f) || !f.view_known || f.layered) return 0;
  if (f.view_format == kFmtRgba8Unorm) return (bits & kBitRgba8) ? 1u : 0u;
  if (f.view_format == kFmtRgba16Sfloat) return (bits & kBitRgba16f) ? 2u : 0u;
  return 0;
}

// At the scope's end (GeomLeft): the draw goes in only above the floor.
inline bool DrawsOk(uint32_t kind, uint32_t scope_draws) { return kind != 0 && scope_draws >= kMinDraws; }

// The right eye repeats the left decision unless left-only.
inline bool RightToo(uint32_t bits) { return !(bits & kBitLeftOnly); }

}  // namespace quest_hudsys
