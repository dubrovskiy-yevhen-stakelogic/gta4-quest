// Census, the depth reference (gta4_quest_occ_split_zsrc, default 0 = today's reference, the X2 copy 822): the pure
// rules of the P8-source pass. Std only. Used by the renderer (quest/hiz/hiz_rec.inc HizZsrcFold / HizZsrcClose,
// quest/occ/occ_split_rec.inc) and the host tests (quest/occ/tests/occ_split_tests.cpp).
//
// Why: the census' depth reference 822 is written by P8, the depth handoff draw, which is a depth-only eye scope
// foveated at vrs_mode 1: in a 2x2 / 4x4 rate zone one fragment covers a block, so a 1 px pole is lost from 822 (vz:
// its own fragments are "farther than the final depth") and a 2 px gap is closed (an object behind it reads "behind the
// final depth": OB). The reference therefore becomes the image P8 READS (805, or G's depth view inside the R3 D2
// rename), folded at P8 before its draw with the same shader and buffer layout (quest/hiz/hiz_fold.h RecordFold). zsrc
// 1: that grid only; 2: that grid AND 822 (the census runs twice: vz / OB / OBE by both references, per VRS zone).
//
// A frame without exactly one usable P8 fold is refused as a whole (zref; the zrefuse index kZrBase + code), never read
// with a guess: no P8 (the fold never ran), more than one P8 (which one is "the" final depth?), a buffer-transport P8
// (no sampled view), the identity guard (a census draw's depth target of the grid's size is neither the image read nor
// the content owner of its last depth resolve), the view, the twin, init, stereo_async, trip, slot busy, stale, size /
// window, no frame token.
//
// Mutation hooks (OCC_ZSRC_MUTANT = 1..6, host tests only; 0 in every real build): 1 the identity guard off, 2 the right
// eye's view = the left eye's (FoldViews), 3 the refusal of a second P8 removed, 4 the reference =
// the coarse copy 822 (occ_split_logic.h ZsrcPick), 5 vz by the source / by 822 swapped in the line
// (occ_split_logic.h FormatZsrcTail), 6 the far / near channels swapped (ZsrcPush; also killed by the host
// synchronization test's striped G, quest/hiz/tests/run_hiz_zsrc_sync.sh).
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>

#include "../stereo/vrs_post_logic.h"

#ifndef OCC_ZSRC_MUTANT
#define OCC_ZSRC_MUTANT 0
#endif

namespace quest_occ {

// gta4_quest_occ_split_zsrc
enum : uint32_t { kZsrcOff = 0, kZsrcP8 = 1, kZsrcBoth = 2, kZsrcMax = 2 };

// The P8-source pass' frame refusals (OccSplitRecState::zrefuse[kZrBase + code]; quest_hiz reasons stay below 16, the
// census-owned refusals at 30 / 31).
enum : uint32_t {
  kZrNone = 0,
  kZrNoP8 = 1,     // no attachment-transport P8 on the frame (the fold never ran)
  kZrMulti = 2,    // more than one P8 on the frame
  kZrBuffer = 3,   // a buffer-transport P8 (no sampled view to fold)
  kZrIdent = 4,    // the identity guard (ZIdentOk)
  kZrView = 5,     // the view P8 samples is not a single-sample depth-only 2D view in SHADER_READ_ONLY, or no G image
  kZrNoTwin = 6,   // no right-eye twin of the view (NdTwinView)
  kZrInit = 7,     // the pass' Vulkan objects
  kZrAsync = 8,    // debug.gta4.stereo_async 1
  kZrTripped = 9,  // the pass' own trip (the census limits)
  kZrBusy = 10,    // the frame slot's previous readback still pending
  kZrStale = 11,   // a rolled-back recording, or no timestamps at the fence
  kZrSize = 12,    // L0Of / the eye windows refused the source size
  kZrNoToken = 13, // no frame token for the recording slot
  kZrCount = 14
};
inline constexpr uint32_t kZrBase = 16;
static_assert(kZrBase + kZrCount <= 30, "zrefuse[30] / [31] are the census' own");
inline const char* ZrName(uint32_t code) {
  static const char* const k[kZrCount] = {"-",      "nop8",   "multi",   "buffer", "ident", "view",  "notwin",
                                          "init",   "async",  "tripped", "busy",   "stale", "size",  "notoken"};
  return code < kZrCount ? k[code] : "?";
}

// One recorded frame's P8 bookkeeping (HizLatch resets it; RecordDepthSurfaceHandoff counts; HizRecord closes it).
struct ZsrcFrame {
  uint32_t p8 = 0;        // depth handoffs (both transports)
  bool buffer = false;    // one of them was a buffer transport
  bool folded = false;    // the fold was recorded (at the first P8)
  uint32_t fold_ref = 0;  // the first P8's own refusal (kZr*), 0 = folded
};
// The frame's verdict at the Present: 0 = the fold is THE frame's final-depth reference.
inline uint32_t ZsrcFrameRefusal(const ZsrcFrame& f) {
  if (f.buffer) return kZrBuffer;
  if (!f.p8) return kZrNoP8;
#if OCC_ZSRC_MUTANT != 3
  if (f.p8 > 1) return kZrMulti;  // (MUTANT 3: a second P8 is not refused)
#endif
  if (f.fold_ref) return f.fold_ref;
  return f.folded ? kZrNone : kZrNoP8;
}

// The identity guard: the depth targets the frame's census draws were noted with (OccSplitDraw: image, logical size).
struct ZIdent {
  uint64_t image = 0;
  uint32_t w = 0, h = 0;
};
struct ZIdTable {
  static constexpr uint32_t kMax = 8;
  ZIdent e[kMax];
  uint32_t n = 0;
  bool over = false;  // more distinct targets than kMax: the guard refuses
  void Clear() { n = 0, over = false; }
  void Add(uint64_t image, uint32_t w, uint32_t h) {
    for (uint32_t i = 0; i < n; ++i)
      if (e[i].image == image && e[i].w == w && e[i].h == h) return;
    if (n == kMax) {
      over = true;
      return;
    }
    e[n++] = ZIdent{image, w, h};
  }
};
// Every noted target of the grid's size must be the image the fold read, or the content owner of the last depth resolve
// into it (805's d810 outside D2). A target of another size is never compared against the grid (zsz), so it may differ.
inline bool ZIdentOk(const ZIdTable& t, uint64_t read_image, uint64_t owner_image, uint32_t gw, uint32_t gh) {
#if OCC_ZSRC_MUTANT == 1
  (void)t, (void)read_image, (void)owner_image, (void)gw, (void)gh;
  return true;  // MUTANT 1: the identity guard off
#else
  if (t.over || !read_image) return false;
  for (uint32_t i = 0; i < t.n; ++i) {
    const ZIdent& x = t.e[i];
    if (x.w != gw || x.h != gh) continue;
    if (x.image != read_image && (!owner_image || x.image != owner_image)) return false;
  }
  return true;
#endif
}

// The fold's views (quest/hiz/hiz_fold.h FoldArgs::views): the left eye's = the view P8 samples, the right eye's = its
// twin (NdTwinView; a layered eye image: layer 1 of the same image).
template <typename V>
inline void FoldViews(V view, V twin, V out[2]) {
  out[0] = view;
#if OCC_ZSRC_MUTANT == 2
  (void)twin;
  out[1] = view;  // MUTANT 2: the right eye reads the left eye's image
#else
  out[1] = twin;
#endif
}

// The fold's push block of one eye (quest/hiz/shaders/hiz_l0x.comp: src_f = the source extent, f, the far channel's
// float offset; dst_wh = the level-0 extent, flags 0, the near channel's offset; the eye's window) into the readback
// buffer's [slot][eye][far, near] planes of `plane` floats (the cull buffer's layout, read by HizZsrcOnSlotCompleted).
inline void ZsrcPush(uint32_t slot, uint32_t eye, uint32_t plane, uint32_t src_w, uint32_t src_h, uint32_t f,
                     uint32_t l0_w, uint32_t l0_h, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t out[12]) {
  const uint32_t first = (slot * 2 + eye) * 2 * plane;
  uint32_t far_at = first, near_at = first + plane;
#if OCC_ZSRC_MUTANT == 6
  std::swap(far_at, near_at);  // MUTANT 6: the channels swapped
#endif
  const int32_t p[12] = {int32_t(src_w), int32_t(src_h), int32_t(f),    int32_t(far_at), int32_t(l0_w), int32_t(l0_h),
                         0,              int32_t(near_at), x0,          y0,              x1,            y1};
  std::copy(p, p + 12, out);
}

// ---- the VRS zone of a census rectangle (the breakdown of zsrc 2) ----------------------------------------------------
// The rate map of a depth eye scope (stereo_tape.cpp BuildRateMap / FoveationFor; quest/stereo/vrs_post_logic.h): on
// only when depth scopes may foveate (NdDepthScopesMayFoveate: a texel, level 1..4, and level 4 or vrs_mode != 0) and
// the census target is the eye image's size.
struct VrsZone {
  bool on = false;
  uint32_t w = 0, h = 0, texel = 0;
  float inner = 0.0f, outer = 0.0f;
};
inline VrsZone VrsZoneOf(bool may_foveate, int level, uint32_t texel, float periph_inner, uint32_t eye_w,
                         uint32_t eye_h, uint32_t grid_w, uint32_t grid_h) {
  VrsZone z;
  if (!may_foveate || !texel || level < 1 || level > 4 || !eye_w || !eye_h || eye_w != grid_w || eye_h != grid_h)
    return z;
  z.on = true;
  z.w = eye_w, z.h = eye_h, z.texel = texel;
  z.inner = quest_vrspost::InnerRadius(level, periph_inner);
  z.outer = quest_vrspost::OuterRadius(level);
  return z;
}
// 0 = 1x1, 1 = 2x2, 2 = 4x4: the FINEST rate over the rectangle (its pixel nearest to the image centre: the radius
// grows outward); 3 = no map / an empty rectangle.
enum : uint32_t { kZone1 = 0, kZone2 = 1, kZone4 = 2, kZoneNone = 3, kZones = 4 };
inline uint32_t ZoneOf(const VrsZone& z, const int16_t r[4]) {
  if (!z.on || r[2] <= r[0] || r[3] <= r[1]) return kZoneNone;
  const int32_t cx = int32_t(z.w / 2), cy = int32_t(z.h / 2);
  const int32_t px = std::clamp(std::clamp<int32_t>(cx, r[0], r[2] - 1), 0, int32_t(z.w) - 1);
  const int32_t py = std::clamp(std::clamp<int32_t>(cy, r[1], r[3] - 1), 0, int32_t(z.h) - 1);
  const uint8_t b = quest_vrspost::RateByte(uint32_t(px) / z.texel, uint32_t(py) / z.texel, z.w, z.h, z.texel, z.inner,
                                            z.outer);
  return b == 0 ? kZone1 : b == 5 ? kZone2 : kZone4;
}

}  // namespace quest_occ
