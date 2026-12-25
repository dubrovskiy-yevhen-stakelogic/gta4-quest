// Foveate the S3 fog (rage_postfx_e2 ps19, 822 + 823 -> 813) and the T4 final composite (F6AE / 7756 / 5D2A -> 813).
// Both are eye passes WITHOUT a depth attachment, so stereo_tape.cpp FoveationFor (eye scopes with depth only) never
// gives them the rate map; together they cost 2.23-2.26 ms scope per frame. gta4_quest_vrs_post (live cvar, default 0 =
// today's path) gives exactly these two scopes the rate map. The std-only rules live here; host test
// quest/stereo/tests/vrs_post_tests.cpp (bash quest/stereo/tests/run_vrs_post_tests.sh).
//
// Mechanism (renderer graphics_system.cpp + quest/deferred/nd_vrs_post.inc, stereo layer stereo_tape.cpp):
//   1. The renderer knows the first command of every scope it begins. When that command is the frame's final composite
//      (bit 1; the TaaFrameStart backward scan, whatever the TAA mode) or the S3 fog draw NdFogDecide accepted this
//      frame (bit 2; nd_fog.inc NdFogAtDraw), it calls quest_stereo::HintPostFov(kind) immediately before
//      vkCmdBeginRendering. The hint is ONE-SHOT and thread-local: the next WBeginRendering takes it (HintSlot).
//      Before hinting, the renderer checks the command's identity a second time (IdentityOk: T4 = a final-composite
//      pixel shader, not temporal; S3 = the command NdFogDecide planned as the fog); a failure is counted (ident=).
//   2. A hinted scope gets the rate map only when every rule of Decide() holds (not the presenter, not a reflection,
//      exactly 1 live colour attachment that is an eye image of g_eye_w x g_eye_h with 1 sample, no depth / stencil,
//      render area inside the eye, viewMask 0, 1 layer, the live level / vrs_mode allow single-colour eye scopes);
//      otherwise 1x1 and the reason is counted. T2 (c720, half size) and copies into a target that is not eye-size
//      are refused by these rules even if hinted by mistake. Decide() CANNOT tell an eye-size full-screen copy /
//      resolve draw (1 colour, eye extent, 1 sample, no depth) from S3 / T4: for those the hint index and the identity
//      check are the only protection (host test: an eye-size copy passes Decide).
//   3. The decision is stored in the scope (Recorder::scope_post_level + scope_fsr): the right eye's replay takes the
//      same attachment whatever gta4_quest_right_fsr_from_left says. GetScopeTreatment does NOT know about post scopes
//      (the hint is set after its callers ran): ScopeTreatment::foveated stays the depth path's (only D1a reads it, for
//      depth scopes).
//   4. HUD guard: the scope of a hinted draw ends at the first command after it (EndDue, called by the record loop;
//      TAA LITE's TaaAtCommand already does that for T4). The stereo layer counts draws per hinted scope: draws1 must
//      be every one of them. brk= counts guard ends of a still-open scope, reopen= those where the next scope begun
//      re-opened the same colour target (the store / load the guard costs, mostly S3).
//   5. Never hinted: P1 (c37 806 alias), P2, P13, T1, X2, T7 (its dither reads gl_FragCoord), HUD T6, T2 / T3.
// Counters (stereo layer, every 5 s, tag GTA4Stereo):
//   vrs-post hint=N acc=N t4=N s3=N rej[shape/size/depth/pres/refl/lvl/norec]=a/b/c/d/e/f/g draws1=N drawsN=N
//   keep=N miss=N ident=N brk[t4/s3]=a/b reopen[t4/s3]=a/b gone[t4/s3]=a/b
//   hint == acc + the rej sum (norec: the hinted begin was outside the recorded frame or dead-skipped).
//   keep = the hinted draw's pipeline is a coverage (KEEP) pipeline: it shades 1x1 under any map, the lever gives 0 for
//   that scope. miss = the T4 / S3 command recorded into a scope it did not begin. gone = the frame's T4 / S3 index was
//   set but never reached a begin or the open scope (consumed by a `continue` hook, or the frame aborted). ident = the
//   renderer refused a hint (IdentityOk).
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace quest_vrspost {

// ---- gta4_quest_vrs_post bits -------------------------------------------------------------------------------------
constexpr uint32_t kBitT4 = 1u;     // the frame's final composite (F6AE / 7756 / 5D2A)
constexpr uint32_t kBitS3 = 2u;     // the S3 fog draw NdFogDecide accepted (warm or live frame)
constexpr uint32_t kBitL4 = 4u;     // these scopes take the level-4 map (2x2 beyond debug.gta4.vrs_inner) instead
constexpr uint32_t kBitsKnown = 7u;
// ---- the hint word (HintPostFov) ----------------------------------------------------------------------------------
constexpr uint32_t kHintT4 = kBitT4, kHintS3 = kBitS3, kHintL4 = kBitL4;
constexpr uint32_t kHintKinds = kHintT4 | kHintS3;
constexpr uint32_t kHintPresenter = 0x100u;  // the renderer's target.uses_presenter
constexpr uint32_t kHintReflection = 0x200u; // the renderer's target.is_reflection
// Counter-only words (HintPostFov counts them, the slot never takes them); brk / reopen / gone carry the kind.
constexpr uint32_t kHintMiss = 0x400u;    // the T4 / S3 command recorded into a scope it did not begin
constexpr uint32_t kHintIdent = 0x800u;   // the renderer refused the hint (IdentityOk)
constexpr uint32_t kHintBreak = 0x1000u;  // | kind: the HUD guard ended the post scope while it was still open
constexpr uint32_t kHintReopen = 0x2000u; // | kind: the next scope begun after that break re-opened the same target
constexpr uint32_t kHintGone = 0x4000u;   // | kind: the frame's T4 / S3 index never reached a begin / the open scope
constexpr uint32_t kHintEvents = kHintMiss | kHintIdent | kHintBreak | kHintReopen | kHintGone;
// | T4's word - an N1-issued hint (F2-E's band passes, O-F2's replays under T4's map). Decided like any hint
// (Decide ignores the bit) but not counted in the vrs-post line.
constexpr uint32_t kHintN1 = 0x8000u;
// Whether a taken hint word goes to the vrs-post counters (hint / acc / rej / draws / keep).
inline bool CountedHint(uint32_t hint) { return hint != 0 && !(hint & kHintN1); }

// The hint for a scope whose first command is `index` (0: no hint). bits = gta4_quest_vrs_post of the frame;
// t4 / s3 = the frame's composite / accepted fog command index (SIZE_MAX: none).
inline uint32_t HintFor(uint32_t bits, size_t index, size_t t4, size_t s3, bool presenter, bool reflection) {
  if (index == SIZE_MAX) return 0;
  uint32_t kind = 0;
  if ((bits & kBitT4) && index == t4) kind = kHintT4;
  else if ((bits & kBitS3) && index == s3) kind = kHintS3;
  if (!kind) return 0;
  return kind | (bits & kBitL4) | (presenter ? kHintPresenter : 0u) | (reflection ? kHintReflection : 0u);
}

// The renderer's second, independent identity check of a hinted command (VrsPostHint): T4 only on a final-composite
// draw (F6AE / 7756 / 5D2A pixel shader, not temporal), S3 only on the command NdFogDecide planned as the fog.
inline bool IdentityOk(uint32_t kind, bool composite_draw, bool planned_fog) {
  if (kind & kHintT4) return composite_draw;
  if (kind & kHintS3) return planned_fog;
  return false;
}

// One-shot hint (thread-local in the stereo layer): Set by HintPostFov, Take by WBeginRendering (every call, recorded
// frame or not, so a hint never outlives the begin it was set for). A counter-only word never arms it.
struct HintSlot {
  uint32_t v = 0;
  void Set(uint32_t hint) { v = (hint & kHintKinds) && !(hint & kHintEvents) ? hint : 0u; }
  uint32_t Take() {
    const uint32_t h = v;
    v = 0;
    return h;
  }
};

// The HUD guard: the scope of the hinted draw at `hinted` ends before `command_index` (the first command after it).
inline bool EndDue(size_t command_index, size_t hinted) { return hinted != SIZE_MAX && command_index > hinted; }

// ---- the accept / reject rules ------------------------------------------------------------------------------------
// kRejNorec: the stereo layer's WBeginRendering returned before deciding (a scope outside the recorded frame, or a
// dead-skipped one) - counted there so that hint == acc + the rej sum.
enum Reject : uint32_t {
  kAccept = 0, kRejShape, kRejSize, kRejDepth, kRejPres, kRejRefl, kRejLvl, kRejNorec, kRejCount
};
inline const char* RejectName(uint32_t r) {
  static const char* const kNames[kRejCount] = {"acc", "shape", "size", "depth", "pres", "refl", "lvl", "norec"};
  return r < kRejCount ? kNames[r] : "?";
}

struct ScopeFacts {
  uint32_t hint = 0;            // HintSlot::Take()
  bool eye = false;             // every attachment an eye image (stereo_tape eye_any && !shared_any)
  uint32_t color_count = 0;     // live colour attachments (imageView != null)
  bool color_known = false;     // the colour view / image were found (extent / samples below are valid)
  uint32_t image_w = 0, image_h = 0;  // the colour attachment's image extent
  uint32_t samples = 1;         // its sample count (VkSampleCountFlagBits value)
  bool depth = false, stencil = false;  // a depth / stencil attachment with a view
  int32_t area_x = 0, area_y = 0;       // render area (the window when windowed)
  uint32_t area_w = 0, area_h = 0;
  uint32_t eye_w = 0, eye_h = 0;        // g_eye_w x g_eye_h
  uint32_t view_mask = 0, layers = 1;
  // FoveationFor's level / mode part (NdDepthScopesMayFoveate): a texel, level 1..4, and level 4 or vrs_mode != 0
  // (vrs_mode 0 = the G-buffer only: no single-colour eye scope takes a map).
  uint32_t texel = 0;
  int live_level = 0;
  int vrs_mode = 0;
  bool map_ready = false;       // the map MapLevel() names is built for this eye size
};

// The map a hinted scope takes: level 4 with kHintL4, else the live level's (debug.gta4.vrs / the VR menu FOVEATION;
// HIGH = 3 is the default: inner 0.40, 4x4 beyond 0.65).
inline int MapLevel(uint32_t hint, int live_level) { return (hint & kHintL4) ? 4 : live_level; }

inline bool LevelAllows(int live_level, int vrs_mode, uint32_t texel) {
  return texel && live_level >= 1 && live_level <= 4 && (live_level == 4 || vrs_mode != 0);
}

inline uint32_t Decide(const ScopeFacts& f) {
  if (f.hint & kHintPresenter) return kRejPres;
  if (f.hint & kHintReflection) return kRejRefl;
  if (!LevelAllows(f.live_level, f.vrs_mode, f.texel) || !f.map_ready) return kRejLvl;
  if (f.depth || f.stencil) return kRejDepth;
  if (!f.eye || f.color_count != 1 || !f.color_known || f.samples != 1 || f.view_mask || f.layers != 1)
    return kRejShape;
  if (!f.eye_w || !f.eye_h || f.image_w != f.eye_w || f.image_h != f.eye_h) return kRejSize;
  if (f.area_x < 0 || f.area_y < 0 || !f.area_w || !f.area_h ||
      uint64_t(f.area_x) + f.area_w > f.eye_w || uint64_t(f.area_y) + f.area_h > f.eye_h)
    return kRejSize;
  return kAccept;
}

// ---- the rate maps (stereo_tape.cpp BuildRateMap; one source for the map and the oracle's disc) --------------------
// Radii in half extents around the image centre. Level 4 (PERIPHERY): 1x1 inside debug.gta4.vrs_inner, 2x2 beyond.
inline float InnerRadius(int level, float periph_inner) {
  static const float kInner[3] = {0.70f, 0.55f, 0.40f};
  return level >= 1 && level <= 3 ? kInner[level - 1] : level == 4 ? periph_inner : 1e30f;
}
inline float OuterRadius(int level) {
  static const float kOuter[3] = {0.95f, 0.80f, 0.65f};
  return level >= 1 && level <= 3 ? kOuter[level - 1] : level == 4 ? 100.0f : 1e30f;
}
// The radius of map texel (tx, ty) (its centre) in a width x height image.
inline float TexelRadius(uint32_t tx, uint32_t ty, uint32_t width, uint32_t height, uint32_t texel) {
  const float nx = ((tx + 0.5f) * texel / float(width)) * 2.0f - 1.0f;
  const float ny = ((ty + 0.5f) * texel / float(height)) * 2.0f - 1.0f;
  return std::sqrt(nx * nx + ny * ny);
}
// The map byte (log2(w) << 2 | log2(h)): 0 = 1x1, 5 = 2x2, 10 = 4x4.
inline uint8_t RateByte(uint32_t tx, uint32_t ty, uint32_t width, uint32_t height, uint32_t texel, float inner,
                        float outer) {
  const float radius = TexelRadius(tx, ty, width, height, texel);
  return radius < inner ? 0 : (radius < outer ? 5 : 10);
}
// Whether pixel (x, y) of the eye image shades 1x1 under a map with this inner radius (its map texel's byte is 0).
// The O-FOG / nd-tol disc: with bit 2 the comparison is restricted to these pixels (the coarse rest differs from the
// 1x1 reference by construction) and the rest is reported separately.
inline bool FullRatePixel(uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t texel, float inner) {
  if (!texel || !width || !height) return true;
  return TexelRadius(x / texel, y / texel, width, height, texel) < inner;
}

// ---- counters ---------------------------------------------------------------------------------------------------
enum Counter : uint32_t {
  kCHint = 0, kCAcc, kCAccT4, kCAccS3, kCRej0,  // kCRej0 + Reject - 1 for kRejShape..kRejNorec
  kCDraws1 = kCRej0 + kRejCount - 1, kCDrawsN, kCKeep, kCMiss, kCIdent, kCBrkT4, kCBrkS3, kCReopenT4, kCReopenS3,
  kCGoneT4, kCGoneS3, kCCount
};
inline uint32_t RejCounter(uint32_t reject) { return kCRej0 + reject - 1; }
// The counter of a counter-only word (kHintEvents), or kCCount (not one; brk / reopen / gone need exactly one kind).
inline uint32_t EventCounter(uint32_t w) {
  if (w & kHintMiss) return kCMiss;
  if (w & kHintIdent) return kCIdent;
  const uint32_t kind = w & kHintKinds;
  if (kind != kHintT4 && kind != kHintS3) return kCCount;
  const bool s3 = kind == kHintS3;
  if (w & kHintBreak) return s3 ? kCBrkS3 : kCBrkT4;
  if (w & kHintReopen) return s3 ? kCReopenS3 : kCReopenT4;
  if (w & kHintGone) return s3 ? kCGoneS3 : kCGoneT4;
  return kCCount;
}
// acc + every rej: equals hint (each taken hint is decided or refused exactly once).
inline uint32_t Decided(const uint32_t c[kCCount]) {
  uint32_t n = c[kCAcc];
  for (uint32_t r = kRejShape; r < kRejCount; ++r) n += c[RejCounter(r)];
  return n;
}
// The 5 s line (no line while every counter is 0).
inline int FormatLine(char* out, size_t size, const uint32_t c[kCCount]) {
  return std::snprintf(out, size,
                       "vrs-post hint=%u acc=%u t4=%u s3=%u rej[shape/size/depth/pres/refl/lvl/norec]=%u/%u/%u/%u/%u/"
                       "%u/%u draws1=%u drawsN=%u keep=%u miss=%u ident=%u brk[t4/s3]=%u/%u reopen[t4/s3]=%u/%u "
                       "gone[t4/s3]=%u/%u",
                       c[kCHint], c[kCAcc], c[kCAccT4], c[kCAccS3], c[RejCounter(kRejShape)], c[RejCounter(kRejSize)],
                       c[RejCounter(kRejDepth)], c[RejCounter(kRejPres)], c[RejCounter(kRejRefl)],
                       c[RejCounter(kRejLvl)], c[RejCounter(kRejNorec)], c[kCDraws1], c[kCDrawsN], c[kCKeep],
                       c[kCMiss], c[kCIdent], c[kCBrkT4], c[kCBrkS3], c[kCReopenT4], c[kCReopenS3], c[kCGoneT4],
                       c[kCGoneS3]);
}

}  // namespace quest_vrspost
