// The pure part of the RP2 infrastructure for the P-H zone, the only GMEM zone R9 kept (14.4: R9
// narrowed to P-H). Standalone (std only, no Vulkan): included by quest/stereo/stereo_tape.cpp
// (global scope: the RP2 conversion, the tape ops and the O-GM oracle live in the stereo layer, where
// every eye scope is already recorded and replayed), by quest/deferred/nd_gmem_plan.inc (inside
// rex::graphics::gta4_native: cvars, the bookkeeping hash, logs) and by the host tests
// quest/deferred/tests/nd_gmem_plan_tests.cpp. #pragma once.
//
// WHAT R9 DOES (S0 only: the same pass content). Every eye scope of the P-H shape - one RGBA16F
// colour attachment (c813) and one D32S8 depth-stencil attachment (d810, depth and stencil the same
// view and layout), store STORE, no resolve, no flags / pNext / multiview (NdRp2ClassifyShape) - is
// begun as a VkRenderPass2 instance instead of a dynamic-rendering scope: one subpass (bit 0x1), or
// two with an empty second subpass reached by the tape op NextSubpass2 (bit 0x2, the slot R9a's F
// takes). The draws, their order, state and descriptor sets are the scope's own; the pipelines are
// their RP2 twins (same create info, renderPass = the compatible pass, subpass 0, the original's
// fragment-shading-rate state, without the dynamic-rendering FSR flag). Nothing else changes.
//
// EXACTNESS (why the pictures are equal bit for bit):
//  * attachments: the same images (left) / twins (right) and views, loadOp / clear values / storeOp
//    of the dynamic scope (NdRp2PlanPass), initialLayout = subpass layout = finalLayout = the
//    scope's imageLayout: no layout transition, so the renderer's layout tracker stays right as it
//    is (the layout it holds after the scope is the finalLayout; the stereo layer verifies this
//    against the renderer's next barrier / scope on the image: NdRp2FinalCheck);
//  * render area: the same (eye window of each eye); loads, clears and stores act on it only;
//  * rate: the same rate attachment and texel size; a scope that the old path does not foveate
//    gets the all-1x1 map (rate 1x1 under any combiner = the old path without an attachment), so
//    every RP2 has the attachment and one twin per pipeline suffices; a foveated scope's right eye
//    takes the left scope's map (R0 right_fsr_from_left; refused without it);
//  * pipelines: the twin differs only in renderPass / subpass (render pass compatibility rules:
//    formats and sample counts equal); shaders, blend, depth / stencil, dynamic state identical;
//  * synchronisation: no subpass dependency to the outside is needed (no layout transition; the
//    renderer's barriers before / after the scope stay); the implicit external dependencies are
//    no-ops for unchanged layouts. With two subpasses a BY_REGION 0 -> 1 dependency orders them.
//  * a bind of a pipeline without a twin, or a barrier inside the scope, SPLITS the instance: the
//    remaining subpasses are stepped through, the pass ends (STORE), and the rest of the scope
//    continues as a dynamic-rendering scope with LOAD (NdRp2ContinueScope): loads and stores are
//    lossless, so the split is exact too (counted; the oracle sees it).
//
// O-GM ORACLE CORE (narrowed to S0 of P-H). Every N-th frame (gta4_quest_nd_gmem_oracle), the item-th
// eligible scope (gta4_quest_nd_gmem_oracle_item; 0 = H1, the first P-H scope) of both eyes is
// recorded a second time into eye-size scratch twins of its two attachments:
//   seed  before the visible scope (A) begins: real attachments (left: the images, right: their
//         twins) copied whole into the scratch twins (the scope's load ops act on the copies);
//   A     the visible scope as the frame records it (RP2 when bit 0x1 = mode R, dynamic = mode S);
//   B     the scope's tape replayed into the scratch twins with the other encoding (alt cross), the
//         same encoding (alt identity), or a negative control (NdGoAlt);
//   cmp   A and B (colour bytes incl. NaN payloads, depth float bits, stencil bytes) copied to a host
//         buffer and compared byte for byte on a worker thread 8 frames later (NdGoMark /
//         NdGoFinish): per eye, the eye window and the whole image.
// A zero with alt cross is evidence that RP2 and dynamic rendering produce the same bits for the
// scope's draws (same input, same commands, same targets / state / sets; only the encoding
// differs). The identity control proves the harness; the negative controls must differ.
//
// BOOKKEEPING HASH (H1, CPU): every EDRAM bookkeeping event of the renderer (content claims, resolve
// swaps, resolve clears) is hashed per frame, once without serials and image handles (the
// SHAPE: equal from frame to frame in a static scene and between nd_gmem 0 and 1, because R9 converts
// scopes below the renderer) and once with serial deltas (FULL). NdGmBookPredictOld is the predictor
// of the old path's events from the R9 events: the identity (S0 changes no bookkeeping); later phases
// (debts of R9a) extend it, the host test keeps its controls.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// ---- cvar bits ---------------------------------------------------------------------------------
// gta4_quest_nd_gmem (hot reload, default 0 = nothing changes).
inline constexpr uint32_t kNdG91Ph = 0x1u;      // P-H-shaped eye scopes as one-subpass RP2 (S0 only)
inline constexpr uint32_t kNdG91TwoSub = 0x2u;  // ... as two subpasses (empty second, NextSubpass2)
inline constexpr uint32_t kNdG91Dry = 0x100u;   // classify only (counters); the GPU path stays old
inline constexpr uint32_t kNdG91Known = kNdG91Ph | kNdG91TwoSub | kNdG91Dry;
// gta4_quest_nd_gmem_flags (launch): pipeline twins for the one- / two-subpass pass.
inline constexpr uint32_t kNdG91FlagTwins = 0x20u;
inline constexpr uint32_t kNdG91FlagTwins2 = 0x40u;

// The frame's effective bits: 0x2 needs 0x1; unknown bits dropped; dry wins over conversion.
inline uint32_t NdG91FrameBits(uint32_t cvar, uint32_t device_flags) {
  uint32_t bits = cvar & kNdG91Known;
  if (!(bits & kNdG91Ph)) bits &= ~kNdG91TwoSub;
  if ((bits & kNdG91TwoSub) && !(device_flags & kNdG91FlagTwins2)) bits &= ~kNdG91TwoSub;
  if ((bits & kNdG91Ph) && !(device_flags & kNdG91FlagTwins)) bits &= ~(kNdG91Ph | kNdG91TwoSub);
  return bits;
}
// Subpasses of the frame's RP2 (1 or 2).
inline uint32_t NdG91Subpasses(uint32_t bits) { return (bits & kNdG91TwoSub) ? 2u : 1u; }

// ---- Vulkan values (std only; stereo_tape.cpp static_asserts them against vulkan_core.h) --------
inline constexpr uint32_t kNdVkFormatR8Uint = 13;
inline constexpr uint32_t kNdVkFormatRgba16f = 97;
inline constexpr uint32_t kNdVkFormatD32S8 = 130;
inline constexpr uint32_t kNdVkLoadLoad = 0, kNdVkLoadClear = 1, kNdVkLoadDontCare = 2;
inline constexpr uint32_t kNdVkStoreStore = 0, kNdVkStoreDontCare = 1, kNdVkStoreNone = 1000301000;
inline constexpr uint32_t kNdVkLayoutGeneral = 1, kNdVkLayoutColor = 2, kNdVkLayoutDs = 3;
inline constexpr uint32_t kNdVkLayoutAttachment = 1000314001;  // VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL
inline constexpr uint32_t kNdVkLayoutFsr = 1000164003;  // FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR
inline constexpr uint32_t kNdVkAspectDepthStencil = 0x2u | 0x4u;

// ---- scope shape --------------------------------------------------------------------------------
struct NdRp2Att {
  bool view = false;       // an image view is attached
  uint64_t view_id = 0;    // the view handle (equality only)
  uint32_t format = 0, samples = 1, layout = 0, load = 0, store = 0;
  bool resolve = false;    // a resolve view / mode
  uint32_t aspects = 0;    // the view's aspect mask (0: not known; a framebuffer's depth-stencil
                           // attachment view of a D32S8 image must carry depth and stencil)
  bool fb_ok = true;       // the view can be a VkFramebuffer attachment (one mip level, identity
                           // swizzle: VUID-VkFramebufferCreateInfo-pAttachments-00883 / 00884; dynamic
                           // rendering does not need the swizzle rule)
};
struct NdRp2Scope {
  uint32_t flags = 0, view_mask = 0, layer_count = 1;
  bool pnext = false;      // the renderer's own pNext on VkRenderingInfo
  uint32_t color_count = 0;
  std::array<NdRp2Att, 8> color{};
  bool has_depth = false, has_stencil = false;
  NdRp2Att depth{}, stencil{};
};

enum NdRp2Refuse : uint32_t {
  kNdRp2Ok = 0,
  kNdRp2RefFlags,        // VkRenderingInfo flags (suspend / resume / secondary contents)
  kNdRp2RefPNext,        // an unknown pNext of the renderer
  kNdRp2RefLayers,       // viewMask / layerCount != 1
  kNdRp2RefColorCount,   // not exactly one live colour attachment
  kNdRp2RefColorFormat,  // colour not RGBA16F
  kNdRp2RefResolve,      // a resolve attachment
  kNdRp2RefNoDepth,      // no depth attachment
  kNdRp2RefDsFormat,     // depth not D32S8
  kNdRp2RefStencil,      // no stencil attachment, or not the depth's view / layout
  kNdRp2RefSamples,      // multisampled
  kNdRp2RefLayout,       // an attachment layout the pass does not take
  kNdRp2RefStoreOp,      // a storeOp other than STORE (a split would lose content)
  kNdRp2RefLoadOp,       // a loadOp other than LOAD / CLEAR / DONT_CARE
  // Decided by the stereo layer (not by the shape):
  kNdRp2RefNotEye,       // shared or mixed scope
  kNdRp2RefMultiview,    // Multiview scope
  kNdRp2RefU3,           // R9 U3-game scope
  kNdRp2RefNoTwins,      // launch flag 0x20 (0x40 for two subpasses) not in force
  kNdRp2RefLiveTwin,     // (unused: an untwinned pre-scope pipeline is "stale", counted
                         // kNdRp2CStaleLive, no refusal; the slot keeps its place)
  kNdRp2RefFsrRight,     // foveated scope without right_fsr_from_left (right rate unknown)
  kNdRp2RefEyePipes,     // O-C1a eye pipeline map armed (oracle only: left tape holds right pipelines)
  kNdRp2RefCreate,       // render pass / framebuffer / rate map creation failed
  kNdRp2RefLayered,      // Layered twins (oracle only)
  kNdRp2RefAsync,        // M5 async right eye: a secondary command buffer cannot begin a render pass
  // R9 (appended: the names above keep their slots):
  kNdRp2RefView,         // an attachment view a framebuffer cannot take (fb_ok false; shape gate, tested last)
  kNdRp2RefExtent,       // the image extent is not the size the rate maps were built for
  kNdRp2RefRate,         // an unexpected rate attachment / texel size, no all-1x1 map, or the FSR state
                         // changed since the twins were created (incompatible twins)
  kNdRp2RefCount
};
inline const char* NdRp2RefuseName(uint32_t r) {
  static const char* const kNames[kNdRp2RefCount] = {
      "ok", "flags", "pnext", "layers", "color_count", "color_format", "resolve", "no_depth",
      "ds_format", "stencil", "samples", "layout", "store_op", "load_op", "not_eye", "multiview",
      "u3", "no_twins", "live_twin", "fsr_right", "eye_pipes", "create", "layered", "async",
      "view", "extent", "rate"};
  return r < kNdRp2RefCount ? kNames[r] : "?";
}

inline bool NdRp2ColorLayoutOk(uint32_t l) {
  return l == kNdVkLayoutColor || l == kNdVkLayoutAttachment || l == kNdVkLayoutGeneral;
}
inline bool NdRp2DsLayoutOk(uint32_t l) {
  return l == kNdVkLayoutDs || l == kNdVkLayoutAttachment || l == kNdVkLayoutGeneral;
}
inline bool NdRp2LoadOk(uint32_t op) {
  return op == kNdVkLoadLoad || op == kNdVkLoadClear || op == kNdVkLoadDontCare;
}

// The P-H shape gate (H zone: [c813] + d810). Order of the tests = order of the reasons.
inline NdRp2Refuse NdRp2ClassifyShape(const NdRp2Scope& s) {
  if (s.flags) return kNdRp2RefFlags;
  if (s.pnext) return kNdRp2RefPNext;
  if (s.view_mask || s.layer_count != 1) return kNdRp2RefLayers;
  if (s.color_count != 1 || !s.color[0].view) return kNdRp2RefColorCount;
  const NdRp2Att& c = s.color[0];
  if (c.format != kNdVkFormatRgba16f) return kNdRp2RefColorFormat;
  if (c.resolve) return kNdRp2RefResolve;
  if (!s.has_depth || !s.depth.view) return kNdRp2RefNoDepth;
  if (s.depth.format != kNdVkFormatD32S8) return kNdRp2RefDsFormat;
  if (s.depth.resolve || s.stencil.resolve) return kNdRp2RefResolve;
  if (!s.has_stencil || !s.stencil.view || s.stencil.view_id != s.depth.view_id ||
      s.stencil.layout != s.depth.layout ||
      (s.depth.aspects && (s.depth.aspects & kNdVkAspectDepthStencil) != kNdVkAspectDepthStencil))
    return kNdRp2RefStencil;
  if (c.samples != 1 || s.depth.samples != 1) return kNdRp2RefSamples;
  if (!NdRp2ColorLayoutOk(c.layout) || !NdRp2DsLayoutOk(s.depth.layout)) return kNdRp2RefLayout;
  if (c.store != kNdVkStoreStore || s.depth.store != kNdVkStoreStore ||
      s.stencil.store != kNdVkStoreStore)
    return kNdRp2RefStoreOp;
  if (!NdRp2LoadOk(c.load) || !NdRp2LoadOk(s.depth.load) || !NdRp2LoadOk(s.stencil.load))
    return kNdRp2RefLoadOp;
  if (!c.fb_ok || !s.depth.fb_ok || !s.stencil.fb_ok) return kNdRp2RefView;
  return kNdRp2Ok;
}

// ---- the render pass ----------------------------------------------------------------------------
// Attachment 0 colour, 1 depth-stencil, 2 rate map (when fsr).
struct NdRp2AttDesc {
  uint32_t format = 0, load = 0, store = 0, stencil_load = kNdVkLoadDontCare,
           stencil_store = kNdVkStoreDontCare, initial = 0, final = 0, ref_layout = 0;
};
struct NdRp2PassDesc {
  uint32_t attachment_count = 0;
  std::array<NdRp2AttDesc, 3> att{};
  bool fsr = false;
  uint32_t fsr_texel = 0;
  uint32_t subpasses = 1;
  uint64_t key = 0;     // the whole description (render pass object cache)
  uint64_t compat = 0;  // the compatibility class (pipeline twins, framebuffers)
};

inline uint64_t NdG91Mix(uint64_t h, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    h ^= (v >> (8 * i)) & 0xFFu;
    h *= 1099511628211ull;
  }
  return h;
}
inline constexpr uint64_t kNdG91Fnv = 1469598103934665603ull;

inline void NdRp2Keys(NdRp2PassDesc& p) {
  uint64_t compat = NdG91Mix(kNdG91Fnv, p.attachment_count);
  compat = NdG91Mix(compat, p.fsr ? 1 : 0);
  compat = NdG91Mix(compat, p.fsr_texel);
  compat = NdG91Mix(compat, p.subpasses);
  uint64_t key = compat;
  for (uint32_t i = 0; i < p.attachment_count; ++i) {
    const NdRp2AttDesc& a = p.att[i];
    compat = NdG91Mix(compat, a.format);
    key = NdG91Mix(key, a.format);
    key = NdG91Mix(key, a.load);
    key = NdG91Mix(key, a.store);
    key = NdG91Mix(key, a.stencil_load);
    key = NdG91Mix(key, a.stencil_store);
    key = NdG91Mix(key, a.initial);
    key = NdG91Mix(key, a.final);
    key = NdG91Mix(key, a.ref_layout);
  }
  p.compat = compat;
  p.key = key;
}

// The pass of an eligible scope (NdRp2ClassifyShape == ok): the scope's ops, initial = reference =
// final = its layouts. finalLayout is what the renderer's tracker holds for the image after the
// dynamic scope (dynamic rendering transitions nothing).
inline NdRp2PassDesc NdRp2PlanPass(const NdRp2Scope& s, bool fsr, uint32_t texel, uint32_t subpasses) {
  NdRp2PassDesc p;
  p.attachment_count = fsr ? 3u : 2u;
  p.fsr = fsr;
  p.fsr_texel = fsr ? texel : 0u;
  p.subpasses = subpasses < 1 ? 1u : (subpasses > 2 ? 2u : subpasses);
  NdRp2AttDesc& c = p.att[0];
  c.format = s.color[0].format;
  c.load = s.color[0].load;
  c.store = s.color[0].store;
  c.initial = c.final = c.ref_layout = s.color[0].layout;
  NdRp2AttDesc& d = p.att[1];
  d.format = s.depth.format;
  d.load = s.depth.load;
  d.store = s.depth.store;
  d.stencil_load = s.stencil.load;
  d.stencil_store = s.stencil.store;
  d.initial = d.final = d.ref_layout = s.depth.layout;
  if (fsr) {
    NdRp2AttDesc& f = p.att[2];
    f.format = kNdVkFormatR8Uint;
    f.load = kNdVkLoadLoad;
    f.store = kNdVkStoreNone;  // the map is never written (bench FsrAtt: LOAD / NONE)
    f.initial = f.final = f.ref_layout = kNdVkLayoutFsr;
  }
  NdRp2Keys(p);
  return p;
}
// The canonical member of a compatibility class (LOAD / STORE, the usual layouts): the render pass
// the twins and the framebuffers are created with.
inline NdRp2PassDesc NdRp2CompatPass(bool fsr, uint32_t texel, uint32_t subpasses) {
  NdRp2Scope s;
  s.color_count = 1;
  s.color[0].view = true;
  s.color[0].format = kNdVkFormatRgba16f;
  s.color[0].layout = kNdVkLayoutColor;
  s.has_depth = s.has_stencil = true;
  s.depth.view = s.stencil.view = true;
  s.depth.format = s.stencil.format = kNdVkFormatD32S8;
  s.depth.layout = s.stencil.layout = kNdVkLayoutDs;
  return NdRp2PlanPass(s, fsr, texel, subpasses);
}
// Render pass compatibility (Vulkan "Render Pass Compatibility"): same attachment count, formats,
// sample counts (all 1 here), subpass structure, rate attachment and texel size; load / store ops
// and layouts may differ.
inline bool NdRp2Compatible(const NdRp2PassDesc& a, const NdRp2PassDesc& b) {
  if (a.attachment_count != b.attachment_count || a.fsr != b.fsr || a.fsr_texel != b.fsr_texel ||
      a.subpasses != b.subpasses)
    return false;
  for (uint32_t i = 0; i < a.attachment_count; ++i)
    if (a.att[i].format != b.att[i].format) return false;
  return true;
}

// The dynamic-rendering continuation after a split: every load LOAD (the pass stored everything:
// storeOps are STORE by the shape gate), stores as the scope's.
inline NdRp2Scope NdRp2ContinueScope(const NdRp2Scope& s) {
  NdRp2Scope c = s;
  for (uint32_t i = 0; i < c.color_count && i < c.color.size(); ++i)
    if (c.color[i].view) c.color[i].load = kNdVkLoadLoad;
  if (c.has_depth) c.depth.load = kNdVkLoadLoad;
  if (c.has_stencil) c.stencil.load = kNdVkLoadLoad;
  return c;
}

// NextSubpass2 calls a split / an end needs from subpass `current` to the last one.
inline uint32_t NdRp2StepsToEnd(uint32_t current, uint32_t subpasses) {
  return current + 1 < subpasses ? subpasses - 1 - current : 0u;
}

// finalLayout check ( "finalLayout in the layout tracker"): the layout the renderer names for the
// image next (oldLayout of its next barrier, or imageLayout of its next scope) must be the pass's
// finalLayout. UNDEFINED as oldLayout discards content and is always consistent.
inline bool NdRp2FinalCheck(uint32_t final_layout, uint32_t next_named_layout) {
  return next_named_layout == 0u || next_named_layout == final_layout;
}

// ---- counters (stereo layer -> renderer) --------------------------------------------------------
enum NdRp2Count : uint32_t {
  kNdRp2CFrames = 0,      // recorded stereo frames with bits != 0
  kNdRp2CEligible,        // eye scopes of the P-H shape
  kNdRp2CScopes,          // converted (left)
  kNdRp2CRight,           // right-eye replays as RP2
  kNdRp2CFoveated,        // converted scopes that were foveated
  kNdRp2CWindowed,        // converted scopes with a window
  kNdRp2CSplitTwin,       // splits: a bind without a twin
  kNdRp2CSplitBarrier,    // splits: a barrier inside the scope
  kNdRp2CTwinBinds,       // binds of twins (left)
  kNdRp2CTwins,           // twins created (one- and two-subpass)
  kNdRp2CTwinFailed,      // twin creation failed
  kNdRp2CTwinSkipped,     // shape matched, unknown pNext: no twin
  kNdRp2CPasses,          // VkRenderPass objects
  kNdRp2CFramebuffers,    // VkFramebuffer objects
  kNdRp2CNextSubpass,     // NextSubpass2 recorded (left + right)
  kNdRp2CFinalOk,         // finalLayout checks that held
  kNdRp2CFinalBad,        // ... that failed
  kNdRp2CDry,             // dry: eligible scopes that would convert
  kNdRp2CStaleLive,       // converted although the pipeline bound before the scope had no twin (left
                          // bound as it is; a draw before the next bind splits: split_twin)
  kNdRp2CRefuseBase,      // + NdRp2Refuse (kNdRp2RefCount entries)
  kNdRp2CCount = kNdRp2CRefuseBase + kNdRp2RefCount
};
inline constexpr uint32_t kNdRp2CountSlots = 48;
inline constexpr uint32_t NdRp2RefuseSlot(uint32_t reason) { return uint32_t(kNdRp2CRefuseBase) + reason; }
static_assert(kNdRp2CCount <= kNdRp2CountSlots, "counter slots");

// ---- O-GM oracle --------------------------------------------------------------------------------
enum NdGoAlt : uint32_t {
  kNdGoAltCross = 0,     // B = the other encoding (RP2 <-> dynamic): the R9 check, must be exact
  kNdGoAltIdentity,      // B = the same encoding: harness control, must be exact
  kNdGoAltSkipLast,      // B omits the scope's last draw: must differ (when the scope draws)
  kNdGoAltSeedZero,      // B's scratch cleared to 0 instead of seeded: must differ
  kNdGoAltNoFsr,         // B 1x1 everywhere: must differ when A was foveated (VRS 4)
  kNdGoAltNoWindow,      // B over the whole image: must differ when A was windowed
  kNdGoAltClearLoad,     // B's colour loads CLEAR (1, 0, 1, 1) instead of the scope's op: must differ
  kNdGoAltCount
};
inline const char* NdGoAltName(uint32_t alt) {
  static const char* const kNames[kNdGoAltCount] = {"cross",   "identity",  "skip-last", "seed-zero",
                                                    "no-fsr",  "no-window", "clear-load"};
  return alt < kNdGoAltCount ? kNames[alt] : "?";
}
inline bool NdGoAltIsControl(uint32_t alt) { return alt >= kNdGoAltSkipLast && alt < kNdGoAltCount; }
// Whether B is recorded as RP2, given A's encoding.
inline bool NdGoBRp2(uint32_t alt, bool a_rp2) { return alt == kNdGoAltIdentity ? a_rp2 : !a_rp2; }
// A control that cannot show anything on this sample (the verdict is "vacuous", not a failure).
// `loads`: some aspect of the scope loads (LOAD); without one and without a window the seed is never
// read (CLEAR / DONT_CARE everywhere), so seed-zero cannot differ.
inline bool NdGoAltVacuous(uint32_t alt, bool foveated, bool windowed, uint32_t draws, bool loads = true) {
  switch (alt) {
    case kNdGoAltSkipLast: return draws == 0;
    case kNdGoAltSeedZero: return !loads && !windowed;
    case kNdGoAltNoFsr: return !foveated;
    case kNdGoAltNoWindow: return !windowed;
    default: return false;
  }
}

struct NdGoRect {
  int32_t x = 0, y = 0;
  uint32_t w = 0, h = 0;
  bool Contains(uint32_t px, uint32_t py) const {
    return int64_t(px) >= x && int64_t(py) >= y && int64_t(px) < int64_t(x) + int64_t(w) &&
           int64_t(py) < int64_t(y) + int64_t(h);
  }
};
// Classes compared: 0 colour (8 bytes / px: RGBA16F incl. sign of zero and NaN payload), 1 depth
// (4 bytes: float bits), 2 stencil (1 byte).
inline constexpr uint32_t kNdGoClasses = 3;
inline constexpr uint32_t kNdGoBpp[kNdGoClasses] = {8, 4, 1};
struct NdGoDiff {
  uint64_t px = 0;                       // pixels compared (w * h)
  uint64_t full = 0, win = 0;            // pixels with any difference: whole image / eye window
  std::array<uint64_t, kNdGoClasses> cls{};  // pixels differing per class (whole image)
  int64_t first_x = -1, first_y = -1;    // first differing pixel in row order
  int64_t x0 = -1, y0 = -1, x1 = -1, y1 = -1;  // bounding box of the differences
};
// Marks the pixels of one class where a and b (tightly packed w * h * bpp) differ into mask (bit
// cls). mask must hold w * h bytes (zeroed by the caller once).
inline void NdGoMark(const uint8_t* a, const uint8_t* b, uint32_t w, uint32_t h, uint32_t cls,
                     std::vector<uint8_t>& mask, NdGoDiff& d) {
  if (cls >= kNdGoClasses || mask.size() < size_t(w) * h) return;
  const uint32_t bpp = kNdGoBpp[cls];
  const size_t row = size_t(w) * bpp;
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* ra = a + y * row;
    const uint8_t* rb = b + y * row;
    if (std::memcmp(ra, rb, row) == 0) continue;
    for (uint32_t x = 0; x < w; ++x) {
      if (std::memcmp(ra + size_t(x) * bpp, rb + size_t(x) * bpp, bpp) != 0) {
        mask[size_t(y) * w + x] |= uint8_t(1u << cls);
        ++d.cls[cls];
      }
    }
  }
}
// Totals of a marked mask: any-class differences in the whole image and in `win`, first, bbox.
inline void NdGoFinish(const std::vector<uint8_t>& mask, uint32_t w, uint32_t h, const NdGoRect& win,
                       NdGoDiff& d) {
  d.px = uint64_t(w) * h;
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      if (!mask[size_t(y) * w + x]) continue;
      ++d.full;
      if (win.Contains(x, y)) ++d.win;
      if (d.first_x < 0) {
        d.first_x = x;
        d.first_y = y;
      }
      d.x0 = d.x0 < 0 ? x : std::min<int64_t>(d.x0, x);
      d.y0 = d.y0 < 0 ? y : std::min<int64_t>(d.y0, y);
      d.x1 = std::max<int64_t>(d.x1, x);
      d.y1 = std::max<int64_t>(d.y1, y);
    }
  }
}
// The verdict of one eye of one sample.
//   exact           no difference (alt cross / identity)
//   DIFF            differences (alt cross / identity): R9 or the harness is wrong
//   control-ok      a negative control differed (as it must)
//   CONTROL-FAILED  a negative control did not differ (the oracle is blind to that class)
//   vacuous         the control cannot apply to this sample (scope not foveated / not windowed / no draw)
//   INVALID         the comparison did not cover the image
inline const char* NdGoVerdict(uint32_t alt, bool vacuous, const NdGoDiff& d, uint64_t expected_px) {
  if (d.px != expected_px || !expected_px) return "INVALID";
  if (NdGoAltIsControl(alt)) {
    if (vacuous) return "vacuous";
    return d.full ? "control-ok" : "CONTROL-FAILED";
  }
  return d.full ? "DIFF" : "exact";
}
// Readback layout of one sample: [eye 0..1][side A, B][colour, depth, stencil], every region 16-byte
// aligned (buffer offsets: depth / stencil copies multiples of 4, the RGBA16F copy a multiple of its
// 8-byte texel - 4-byte alignment broke that for w * h odd modulo 2 / 4).
inline uint64_t NdGoRegionBytes(uint32_t w, uint32_t h, uint32_t cls) {
  return (uint64_t(w) * h * kNdGoBpp[cls] + 15u) & ~uint64_t(15);
}
inline uint64_t NdGoRegionOffset(uint32_t w, uint32_t h, uint32_t eye, uint32_t side, uint32_t cls) {
  uint64_t per_side = 0;
  for (uint32_t c = 0; c < kNdGoClasses; ++c) per_side += NdGoRegionBytes(w, h, c);
  uint64_t off = (uint64_t(eye) * 2u + side) * per_side;
  for (uint32_t c = 0; c < cls; ++c) off += NdGoRegionBytes(w, h, c);
  return off;
}
inline uint64_t NdGoReadbackBytes(uint32_t w, uint32_t h) { return NdGoRegionOffset(w, h, 2, 0, 0); }

// ---- bookkeeping hash -------------------------------------------------------------
enum NdGmBookKind : uint32_t {
  kNdGmBookClaim = 1,      // ClaimSurfaceContent (guest key, write kind, aspects)
  kNdGmBookSwap = 2,       // ExecuteResolveSwap (surface key, texture key)
  kNdGmBookResolveClear = 3,  // RecordResolveClears (colour / depth flags, destination keys)
};
struct NdGmBookEvent {
  uint32_t kind = 0;
  uint64_t key = 0;     // guest handle / address of the surface(s), stable across frames
  uint32_t arg = 0;     // write kind / flags
  uint32_t aspects = 0;
  uint64_t serial = 0;  // the renderer's write serial (0: none)
};
struct NdGmBook {
  uint64_t shape = kNdG91Fnv, full = kNdG91Fnv;
  uint32_t events = 0;
  uint64_t first_serial = 0;
  bool have_serial = false;
  void Add(const NdGmBookEvent& e) {
    ++events;
    shape = NdG91Mix(shape, e.kind);
    shape = NdG91Mix(shape, e.key);
    shape = NdG91Mix(shape, e.arg);
    shape = NdG91Mix(shape, e.aspects);
    full = NdG91Mix(full, e.kind);
    full = NdG91Mix(full, e.key);
    full = NdG91Mix(full, e.arg);
    full = NdG91Mix(full, e.aspects);
    if (e.serial) {
      if (!have_serial) {
        have_serial = true;
        first_serial = e.serial;
      }
      full = NdG91Mix(full, e.serial - first_serial);
    }
  }
  void Reset() { *this = NdGmBook{}; }
};
// The old path's events predicted from the events of an R9 frame ( "CPU hash"): R9 (S0 only, below
// the renderer) changes no bookkeeping, so the prediction is the identity. R9a will add its debts
// here (each skipped write -> the event the old path makes).
inline std::vector<NdGmBookEvent> NdGmBookPredictOld(const std::vector<NdGmBookEvent>& r91,
                                                     uint32_t /*bits*/) {
  return r91;
}
inline NdGmBook NdGmBookOf(const std::vector<NdGmBookEvent>& events) {
  NdGmBook b;
  for (const NdGmBookEvent& e : events) b.Add(e);
  return b;
}
