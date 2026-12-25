// The pure part of G2b "one present pass" shared by the G0 census (quest/m28/m28_g05.inc, step S1) and the G2b plan
// (NdG2bPlanPrepare, step S5), so the census measures exactly the predicates the plan will apply. Over NdCmdLite
// records only (nd_cmd_lite.h): no NativeCommand scan (lesson F1, +2.1 ms of recorder); the few T4 facts the
// records do not hold (temporal / split postfx / bulb) come from the caller as NdG2bT4Extra (one command, not a
// scan).
//
// THE FRAME SHAPE (design 2.1). T4 = the composite (PS 7756 / 5D2A / F6AE, GS QuestEdgeBlurComposite), one draw
// writing 813 (RGBA16F) whose colour[0] is the surface of the frame's final resolve (813 -> frontbuffer, the
// LAST record of the frame: present_from_surface requires command_index + 1 == frame size). The window is
// (T4, final resolve): radar T5 and HUD T6 draw into 813 there.
//
// SURFACE IDENTITY. "813" is every key equal to the final resolve's source in what the walk's
// SurfaceDescriptorsEqual (GS:3763) compares and the record holds: handle, EDRAM base (address & 0x7FF), base
// (pitch + sample type), width, height (NdG2bSameSurface; the record's 20-byte key also holds the address
// word's format bits, which the walk ignores). A composite draw whose colour[0] has 813's handle but another
// identity is counted (NdG2bFind.near) for the no_composite diagnosis.
//
// THE VERDICT (design 2.4), first failing in this order:
//   present_none  the frame's last record is not a resolve with its bytes (no final resolve to fold)
//   no_composite  no composite draw writes the final resolve's source at colour[0]
//   gate_*        the composite's own gate: mrt (colour_used != 1), blend (an attached slot blends), mask (slot 0
//                 write mask != 0xF), ds (depth / stencil effect), alpha_test (enabled: the record has no
//                 function), a2c, temporal (temporal_composite_mode), split (split postfx POSSIBLE: the walk
//                 decides split_postfx_applied only later, GS:38617 / 38766 - the caller predicts it before the
//                 walk), sun (sun shafts possible, GS:38619), bulb
//   reader813     in the window a resolve with source 813 (other than the final one), a draw sampling a
//                 generation resolved from 813 in the window, a handoff of such a generation or into 813
//   blend         a draw into 813 whose blend the overlay cannot represent (NdG2bBlendRepresentable)
//   mask          a draw into 813 with an RGB write mask neither 0 nor 0x7, 813 as colour i > 0 (MRT), a
//                 clear of 813, a resolve that clears 813 (other than the final one), a handoff INTO 813 (a
//                 write), 813 multisampled (sample type of its key)
//   alias         another key that may be 813's host IMAGE touched in the window: the same handle with another
//                 identity (conservative, as NdR3PlanKey::SameHandle) or, for a key in a COLOUR role, the same
//                 guest placement (EDRAM base tiles, sample pitch / width / height: FindPlacementOwner's
//                 GuestPlacementKey, whose depth flag keeps a depth-stencil such as radar d810 apart). A mere EDRAM
//                 overlap is NOT an alias of the host image (host images do not share EDRAM): it is counted as
//                 `ovl` (information only; span = ceil(sample pitch / 80) x ceil(sample height / 16) tiles, x2 for
//                 a 64-bpp colour format, modulo the 2048 tiles of EDRAM - at the Quest's eye size 813 alone
//                 exceeds 2048 tiles, so every other key overlaps it)
//   input_rewritten  a resolve in the window writes a generation T4 samples
//   present       the frame-shape part of present_from_surface fails (GS:37734-37785): final resolve of a
//                 depth surface, MSAA resolve flags (0x300), a format exponent; or an environment input of
//                 NdG2bPresentEnv (off cvar, hdr output, SMAA / SSAA, temporal, fire / diagnostic frame).
//                 The walk-state inputs (placement owner, ever_written, 120-frame texture_input window, CPU
//                 read, swap) are NOT predicted here: S5's late insurance (2.4 item 9) closes them.
//   warm / tripped / lite_off / stereo   the plan's own (the census reports lite_off for frames without a view)
//
// BLEND (RB_BLENDCONTROL of slot 0, registers.h RB_BLENDCONTROL; factors / ops xenos.h): the overlay keeps
// rgb = O (premultiplied fp16 accumulation) and a = T = prod(df) - exact only for a SCALAR destination factor
// and op ADD: dst in {ZERO, ONE, SRC_ALPHA, 1-SRC_ALPHA, CONST_ALPHA, 1-CONST_ALPHA}. Not representable:
// a factor reading the destination (DST_COLOR, 1-DST_COLOR, DST_ALPHA, 1-DST_ALPHA, SRC_ALPHA_SATURATE - any of
// the four factors, or the record's kNdLiteDstAlpha), op MIN / MAX / SUBTRACT / REV_SUBTRACT (v1), a per-channel
// destination factor (SRC_COLOR, 1-SRC_COLOR, CONSTANT_COLOR, 1-CONSTANT_COLOR).
//
// Pure header: std + nd_cmd_lite.h (host test quest/m28/tests/g05_tests.cpp). Included at global scope (tests)
// and inside namespace rex::graphics::gta4_native (quest/m28/m28_g05.inc). Every function is inline.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "nd_cmd_lite.h"

// ---- surface identity, host aliasing, EDRAM overlap ---------------------------------------------------------
// The walk's SurfaceDescriptorsEqual on the fields a record holds (format / sample_type: not in the key).
inline bool NdG2bSameSurface(const NdLiteKey& a, const NdLiteKey& b) {
  return a.handle == b.handle && ((a.address ^ b.address) & 0x7FFu) == 0 && a.base == b.base &&
         a.width == b.width && a.height == b.height;
}
// GuestPlacementKey without its depth flag (surface_view.h DecodeGuestSurfaceView; NdR3PlanKey::PlacementKey):
// {base tiles, sample pitch, sample width, sample height}; false: undecodable (no owner).
inline bool NdG2bPlacement(const NdLiteKey& k, uint32_t out[4]) {
  const uint32_t samples = (k.base >> 16) & 3u;
  if (!k.handle || !k.width || !k.height || samples > 2u) return false;
  const uint32_t sx = samples >= 2u ? 2u : 1u, sy = samples >= 1u ? 2u : 1u;
  out[0] = k.address & 0x7FFu;
  out[1] = (k.base & 0x3FFFu) * sx;
  out[2] = k.width * sx;
  out[3] = k.height * sy;
  return out[1] != 0;
}
// May `k` (a depth-stencil when `depth`) be the host image of the colour surface `hdr` (another identity)? Same
// handle, or - a colour key only: FindPlacementOwner's GuestPlacementKey holds the depth flag - the same guest
// placement.
inline bool NdG2bMayAlias(const NdLiteKey& k, bool depth, const NdLiteKey& hdr) {
  if (!k.handle || !hdr.handle || NdG2bSameSurface(k, hdr)) return false;
  if (k.handle == hdr.handle) return true;
  if (depth) return false;
  uint32_t a[4], b[4];
  return NdG2bPlacement(k, a) && NdG2bPlacement(hdr, b) && a[0] == b[0] && a[1] == b[1] && a[2] == b[2] &&
         a[3] == b[3];
}
inline constexpr uint32_t kNdG2bEdramTiles = 2048;
// EDRAM tiles of a key: start (address & 0x7FF) and count; depth: the key is a depth-stencil (32 bpp), else a
// colour whose RB_COLOR_INFO format (address bits 16-19) 5 / 7 / 15 (16_16_16_16, 16_16_16_16_FLOAT,
// 32_32_FLOAT) is 64 bpp. false: undecodable.
inline bool NdG2bEdramSpan(const NdLiteKey& k, bool depth, uint32_t& start, uint32_t& tiles) {
  uint32_t p[4];
  if (!NdG2bPlacement(k, p)) return false;
  const uint32_t fmt = (k.address >> 16) & 0xFu;
  const bool wide = !depth && (fmt == 5u || fmt == 7u || fmt == 15u);
  start = p[0];
  tiles = ((p[1] + 79u) / 80u) * ((p[3] + 15u) / 16u) * (wide ? 2u : 1u);
  return tiles != 0;
}
inline bool NdG2bEdramOverlap(uint32_t s0, uint32_t n0, uint32_t s1, uint32_t n1) {
  if (n0 >= kNdG2bEdramTiles || n1 >= kNdG2bEdramTiles) return true;
  const uint32_t d01 = (s1 - s0) & (kNdG2bEdramTiles - 1u), d10 = (s0 - s1) & (kNdG2bEdramTiles - 1u);
  return d01 < n0 || d10 < n1;
}

// ---- the composite --------------------------------------------------------------------------------------
inline constexpr uint64_t kNdG2bPsComposite7756 = 0x7756A65D296806FFull;
inline constexpr uint64_t kNdG2bPsComposite5D2A = 0x5D2A71133DA823F7ull;
inline constexpr uint64_t kNdG2bPsCompositeF6AE = 0xF6AEB9A606561C54ull;
inline constexpr bool NdG2bIsCompositePs(uint64_t ps) {
  return ps == kNdG2bPsComposite7756 || ps == kNdG2bPsComposite5D2A || ps == kNdG2bPsCompositeF6AE;
}

// ---- blend decoder ----------------------------------------------------------------------------------------
enum : uint32_t {  // xenos::BlendFactor
  kNdG2bFZero = 0, kNdG2bFOne = 1, kNdG2bFSrcColor = 4, kNdG2bFOneMinusSrcColor = 5, kNdG2bFSrcAlpha = 6,
  kNdG2bFOneMinusSrcAlpha = 7, kNdG2bFDstColor = 8, kNdG2bFOneMinusDstColor = 9, kNdG2bFDstAlpha = 10,
  kNdG2bFOneMinusDstAlpha = 11, kNdG2bFConstColor = 12, kNdG2bFOneMinusConstColor = 13,
  kNdG2bFConstAlpha = 14, kNdG2bFOneMinusConstAlpha = 15, kNdG2bFSrcAlphaSat = 16,
};
enum : uint32_t {  // xenos::BlendOp
  kNdG2bOpAdd = 0, kNdG2bOpSub = 1, kNdG2bOpMin = 2, kNdG2bOpMax = 3, kNdG2bOpRevSub = 4,
};
struct NdG2bBlend {
  uint32_t sc = 1, cop = 0, dc = 0, sa = 1, aop = 0, da = 0;
};
inline constexpr NdG2bBlend NdG2bDecodeBlend(uint32_t b) {
  return {b & 0x1Fu, (b >> 5) & 7u, (b >> 8) & 0x1Fu, (b >> 16) & 0x1Fu, (b >> 21) & 7u, (b >> 24) & 0x1Fu};
}
inline constexpr bool NdG2bFactorReadsDst(uint32_t f) {
  return f == kNdG2bFDstColor || f == kNdG2bFOneMinusDstColor || f == kNdG2bFDstAlpha ||
         f == kNdG2bFOneMinusDstAlpha || f == kNdG2bFSrcAlphaSat;
}

// The census histogram classes of a draw into 813 (design 1.1 item 3). The first that applies:
//   nocolor  RGB write mask 0 (does not touch the overlay's colour)        representable
//   maskp    RGB write mask neither 0 nor 0x7                              NOT (reason mask)
//   dstread  any factor reads the destination, or kNdLiteDstAlpha          NOT
//   minmax   colour op MIN / MAX                                           NOT
//   sub      colour op SUBTRACT / REV_SUBTRACT                             NOT
//   perchan  per-channel destination factor (SRC_COLOR, CONSTANT_COLOR...) NOT
//   opaque   ADD, dst ZERO                                                 representable
//   add      ADD, dst ONE                                                  representable
//   over     ADD, src SRC_ALPHA, dst 1-SRC_ALPHA                           representable
//   premul   ADD, src ONE, dst 1-SRC_ALPHA                                 representable
//   const    ADD, dst CONST_ALPHA / 1-CONST_ALPHA                          representable
//   other    ADD with a representable dst not named above (dst SRC_ALPHA, or 1-SRC_ALPHA with another src)
enum NdG2bBlendClass : uint8_t {
  kNdG2bBlNoColor = 0, kNdG2bBlMaskPartial, kNdG2bBlDstRead, kNdG2bBlMinMax, kNdG2bBlSub, kNdG2bBlPerChan,
  kNdG2bBlOpaque, kNdG2bBlAdd, kNdG2bBlOver, kNdG2bBlPremul, kNdG2bBlConst, kNdG2bBlOther, kNdG2bBlCount
};
inline constexpr const char* kNdG2bBlendNames[kNdG2bBlCount] = {
    "nocolor", "maskp", "dstread", "minmax", "sub", "perchan", "opaque", "add", "over", "premul", "const", "other"};
inline constexpr bool NdG2bBlendRepresentable(NdG2bBlendClass c) {
  return c == kNdG2bBlNoColor || c >= kNdG2bBlOpaque;
}
// b0 = blend_controls[0]; mask4 = slot 0's write mask (R 1, G 2, B 4, A 8); dst_alpha = kNdLiteDstAlpha.
inline constexpr NdG2bBlendClass NdG2bClassifyBlend(uint32_t b0, uint32_t mask4, bool dst_alpha) {
  const uint32_t rgb = mask4 & 7u;
  if (!rgb) return kNdG2bBlNoColor;
  if (rgb != 7u) return kNdG2bBlMaskPartial;
  const NdG2bBlend b = NdG2bDecodeBlend(b0);
  if (dst_alpha || NdG2bFactorReadsDst(b.sc) || NdG2bFactorReadsDst(b.dc) || NdG2bFactorReadsDst(b.sa) ||
      NdG2bFactorReadsDst(b.da))
    return kNdG2bBlDstRead;
  if (b.cop == kNdG2bOpMin || b.cop == kNdG2bOpMax) return kNdG2bBlMinMax;
  if (b.cop != kNdG2bOpAdd) return kNdG2bBlSub;
  switch (b.dc) {
    case kNdG2bFZero: return kNdG2bBlOpaque;
    case kNdG2bFOne: return kNdG2bBlAdd;
    case kNdG2bFOneMinusSrcAlpha:
      return b.sc == kNdG2bFSrcAlpha ? kNdG2bBlOver : b.sc == kNdG2bFOne ? kNdG2bBlPremul : kNdG2bBlOther;
    case kNdG2bFSrcAlpha: return kNdG2bBlOther;
    case kNdG2bFConstAlpha:
    case kNdG2bFOneMinusConstAlpha: return kNdG2bBlConst;
    default: return kNdG2bBlPerChan;  // SRC_COLOR, 1-SRC_COLOR, CONSTANT_COLOR, 1-CONSTANT_COLOR (+ unknown codes)
  }
}

// ---- reasons ------------------------------------------------------------------------------------------------
enum NdG2bWhy : uint8_t {
  kNdG2bOk = 0, kNdG2bPresentNone, kNdG2bNoComposite, kNdG2bGateMrt, kNdG2bGateBlend, kNdG2bGateMask,
  kNdG2bGateDs, kNdG2bGateAlphaTest, kNdG2bGateA2c, kNdG2bGateTemporal, kNdG2bGateSplit, kNdG2bGateSun,
  kNdG2bGateBulb, kNdG2bReader813, kNdG2bBlend, kNdG2bMask, kNdG2bAlias, kNdG2bInputRewritten, kNdG2bPresent, kNdG2bWarm,
  kNdG2bTripped, kNdG2bLiteOff, kNdG2bStereo, kNdG2bWhyCount
};
inline constexpr const char* kNdG2bWhyNames[kNdG2bWhyCount] = {
    "ok", "present_none", "no_composite", "gate_mrt", "gate_blend", "gate_mask", "gate_ds", "gate_alpha_test",
    "gate_a2c", "gate_temporal", "gate_split", "gate_sun", "gate_bulb", "reader813", "blend", "mask", "alias",
    "input_rewritten", "present", "warm", "tripped", "lite_off", "stereo"};

// T4's facts outside the record (one NativeCommand read by the caller; known = false: not checked). split / sun
// are PREDICTIONS before the walk (the walk sets split_postfx_applied at GS:38617 / 38766, after the plan):
// split = modern shaders on && SupportsSplitPostFx(PS) && the pixel override is selected (the walk's
// split_dof_draw), sun = modern shaders on && SupportsSplitPostFx(PS) (sun_shafts_draw without
// fusion_cloud_ready_, which the walk sets later) - conservative: possible, not certain.
struct NdG2bT4Extra {
  bool known = false;
  bool temporal = false;  // temporal_composite_mode != 0
  bool split = false;     // split postfx possible
  bool sun = false;       // sun shafts possible
  bool bulb = false;      // bulb_trace
};
// present_from_surface's environment inputs of the frame (GS:37734-37737); all false = not blocking.
struct NdG2bPresentEnv {
  bool off = false;       // gta4_native_present_from_surface false
  bool hdr_output = false;
  bool smaa = false, ssaa = false;
  bool temporal = false;  // temporal_active_ / temporal_display_ready_
  bool diag = false;      // diagnostic / fire / content-probe frame
};

// ---- finding T4 ---------------------------------------------------------------------------------------------
struct NdG2bFind {
  size_t last = SIZE_MAX;  // the final resolve (the frame's last record), SIZE_MAX: none
  size_t t4 = SIZE_MAX;
  uint16_t hdr = 0;        // key index of the final resolve's source (813)
  uint32_t near = 0;       // no_composite: composite draws whose colour[0] has 813's handle, another identity
  NdG2bWhy why = kNdG2bOk; // present_none / no_composite / gate_* / ok
};

// The composite gate on T4's record (+ its extra facts).
inline NdG2bWhy NdG2bCompositeGate(const NdCmdLite& r, const NdG2bT4Extra& x) {
  if ((r.used & 0xFu) != 1u) return kNdG2bGateMrt;
  if (r.bits & kNdLiteBlend) return kNdG2bGateBlend;
  if ((r.w & 0xFu) != 0xFu) return kNdG2bGateMask;
  if (r.bits & kNdLiteDsEffect) return kNdG2bGateDs;
  if (r.bits & kNdLiteAlphaTest) return kNdG2bGateAlphaTest;
  if (r.bits & kNdLiteA2c) return kNdG2bGateA2c;
  if (x.known && x.temporal) return kNdG2bGateTemporal;
  if (x.known && x.split) return kNdG2bGateSplit;
  if (x.known && x.sun) return kNdG2bGateSun;
  if (x.known && x.bulb) return kNdG2bGateBulb;
  return kNdG2bOk;
}

inline bool NdG2bIsDraw(const NdCmdLite& r) { return NdGmKind(r.kind) == NdGmKind::kDraw; }
// Is key index `k` 813 (index equality, else NdG2bSameSurface)?
inline bool NdG2bIs(const NdLiteView& v, uint16_t k, uint16_t hdr) {
  return k != 0 && hdr != 0 && (k == hdr || NdG2bSameSurface(v.Key(k), v.Key(hdr)));
}
inline bool NdG2bWritesSlot(const NdLiteView& v, const NdCmdLite& r, uint32_t slot, uint16_t hdr) {
  return (r.bits & kNdLiteHasPs) && (r.used >> slot & 1u) && NdG2bIs(v, r.key[1 + slot], hdr);
}

// The final resolve and T4 (backward scan from the end, design 2.4 cost note); the gate is NdG2bCompositeGate.
inline NdG2bFind NdG2bFindT4(const NdLiteView& v) {
  NdG2bFind o;
  const size_t n = v.size();
  if (!n) {
    o.why = kNdG2bPresentNone;
    return o;
  }
  const NdCmdLite& last = v.Rec(n - 1);
  if (NdGmKind(last.kind) != NdGmKind::kResolve || !(last.bits & kNdLiteBytesOk) || !last.key[0]) {
    o.why = kNdG2bPresentNone;
    return o;
  }
  o.last = n - 1;
  o.hdr = last.key[0];
  const uint32_t handle = v.Key(o.hdr).handle;
  for (size_t i = n - 1; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    if (!NdG2bIsDraw(r) || !(r.bits & kNdLiteHasPs) || !NdG2bIsCompositePs(r.a)) continue;
    if (NdG2bWritesSlot(v, r, 0, o.hdr)) {
      o.t4 = i;
      return o;
    }
    if ((r.used & 1u) && r.key[1] && v.Key(r.key[1]).handle == handle) ++o.near;
  }
  o.why = kNdG2bNoComposite;
  return o;
}

// The frame-shape part of the present predicate on the final resolve (normalized flags in b0): not a depth
// resolve ((flags & 7) == 4), no MSAA resolve bits (0x300), exponent 0 / no format parameters (kNdLiteExp0).
inline bool NdG2bPresentShapeOk(const NdCmdLite& last) {
  return (last.b0 & 7u) != 4u && !(last.b0 & 0x300u) && (last.bits & kNdLiteExp0);
}
inline bool NdG2bPresentEnvOk(const NdG2bPresentEnv& e) {
  return !e.off && !e.hdr_output && !e.smaa && !e.ssaa && !e.temporal && !e.diag;
}

// ---- the window (T4, last) ----------------------------------------------------------------------------------
enum NdG2bReaderKind : uint8_t { kNdG2bRdResolve = 0, kNdG2bRdSampled, kNdG2bRdHandoff, kNdG2bRdCount };
inline constexpr const char* kNdG2bReaderNames[kNdG2bRdCount] = {"res", "smp", "hof"};

struct NdG2bWindow {
  uint32_t draws = 0;       // every draw in the window
  uint32_t hud = 0;         // draws writing 813 at slot 0
  uint32_t scopes = 0;      // runs of draws / clears with the same five keys (an estimate of the scopes; only a
                            // resolve / handoff or another key tuple ends a run)
  std::array<uint32_t, kNdG2bBlCount> blend{};
  uint32_t depth_used = 0, depth_test = 0, depth_write = 0, stencil = 0, alpha_test = 0, a2c = 0;
  std::array<uint32_t, kNdG2bRdCount> readers{};
  uint32_t clear813 = 0, mrt813 = 0, write813 = 0, alias = 0, ovl = 0, inrw = 0;
  bool msaa813 = false;        // 813's key is multisampled (sample type != 0)
  bool present_shape = false;  // NdG2bPresentShapeOk(final resolve)
};

// Scans (t4, last) of `v`. on_hud(index, record, class) for every draw into 813 at slot 0; on_reader(index,
// record, kind) for every reader of 813. Both may be no-ops (the plan).
template <typename OnHud, typename OnReader>
inline NdG2bWindow NdG2bScanWindow(const NdLiteView& v, const NdG2bFind& f, OnHud&& on_hud, OnReader&& on_reader) {
  NdG2bWindow w;
  if (f.t4 == SIZE_MAX || f.last == SIZE_MAX || f.t4 >= f.last) return w;
  const NdCmdLite& t4 = v.Rec(f.t4);
  const uint16_t hdr = f.hdr;
  const NdLiteKey& hk = v.Key(hdr);
  w.msaa813 = ((hk.base >> 16) & 3u) != 0;
  w.present_shape = NdG2bPresentShapeOk(v.Rec(f.last));
  uint32_t h_start = 0, h_tiles = 0;
  const bool h_span = NdG2bEdramSpan(hk, false, h_start, h_tiles);
  // T4's inputs (generations it samples).
  std::array<uint64_t, 32> inputs{};
  uint32_t n_inputs = 0;
  {
    uint32_t g = t4.tex_off;
    for (uint32_t m = t4.tex_mask; m && n_inputs < inputs.size(); m &= m - 1u, ++g) inputs[n_inputs++] = v.Gen(g);
  }
  const auto is_input = [&](uint64_t gen) {
    for (uint32_t k = 0; k < n_inputs; ++k)
      if (inputs[k] == gen) return true;
    return false;
  };
  // Generations resolved from 813 inside the window (a handful).
  std::vector<uint64_t> from813;
  const auto produced = [&](uint64_t gen) {
    for (const uint64_t x : from813)
      if (x == gen) return true;
    return false;
  };
  const auto is813 = [&](uint16_t k) { return NdG2bIs(v, k, hdr); };
  // 0: not 813's image; 1: may be 813's host image (alias); 2: EDRAM overlap only (ovl).
  const auto other = [&](uint16_t k, bool depth) -> int {
    if (!k || is813(k)) return 0;
    const NdLiteKey& x = v.Key(k);
    if (NdG2bMayAlias(x, depth, hk)) return 1;
    uint32_t s0 = 0, n0 = 0;
    return h_span && NdG2bEdramSpan(x, depth, s0, n0) && NdG2bEdramOverlap(s0, n0, h_start, h_tiles) ? 2 : 0;
  };
  const auto touch = [&](int a, int& worst) {  // (alias wins over ovl)
    if (a == 1 || (a == 2 && worst == 0)) worst = a;
  };
  const auto count = [&](int worst) {
    if (worst == 1) ++w.alias;
    else if (worst == 2) ++w.ovl;
  };
  std::array<uint16_t, 5> run{};
  bool in_run = false;
  for (size_t i = f.t4 + 1; i < f.last; ++i) {
    const NdCmdLite& r = v.Rec(i);
    const NdGmKind kind = NdGmKind(r.kind);
    if (kind == NdGmKind::kDraw || kind == NdGmKind::kClear) {
      if (!(r.bits & kNdLiteHasPs)) {
        in_run = false;
        continue;
      }
      std::array<uint16_t, 5> keys{r.key[0], r.key[1], r.key[2], r.key[3], r.key[4]};
      if (!in_run || keys != run) ++w.scopes;
      run = keys;
      in_run = true;
      const uint32_t cu = r.used & 0xFu;
      int worst = 0;
      if (r.used & 0x10u) touch(other(r.key[0], true), worst);
      for (uint32_t s = 0; s < 4; ++s)
        if (cu >> s & 1u) touch(other(r.key[1 + s], false), worst);
      count(worst);
      if (kind == NdGmKind::kClear) {
        for (uint32_t s = 0; s < 4; ++s)
          if (NdG2bWritesSlot(v, r, s, hdr)) {
            ++w.clear813;
            break;
          }
        continue;
      }
      ++w.draws;
      for (uint32_t s = 1; s < 4; ++s)
        if (NdG2bWritesSlot(v, r, s, hdr)) ++w.mrt813;
      // samplers of a generation resolved from 813 in the window
      if (!from813.empty()) {
        uint32_t g = r.tex_off;
        for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++g)
          if (produced(v.Gen(g))) {
            ++w.readers[kNdG2bRdSampled];
            on_reader(i, r, kNdG2bRdSampled);
            break;
          }
      }
      if (!NdG2bWritesSlot(v, r, 0, hdr)) continue;
      ++w.hud;
      const NdG2bBlendClass c = NdG2bClassifyBlend(r.b0, r.w & 0xFu, (r.bits & kNdLiteDstAlpha) != 0);
      ++w.blend[c];
      if (r.used & 0x10u) ++w.depth_used;
      if (r.bits & kNdLiteDepthTest) ++w.depth_test;
      if (r.bits & kNdLiteDepthWrite) ++w.depth_write;
      if (r.bits & kNdLiteStencil) ++w.stencil;
      if (r.bits & kNdLiteAlphaTest) ++w.alpha_test;
      if (r.bits & kNdLiteA2c) ++w.a2c;
      on_hud(i, r, c);
      continue;
    }
    if (kind == NdGmKind::kResolve) {
      in_run = false;
      // (without the bytes only the destination is known: the source may be 813 -> counted as a reader)
      const bool bytes = (r.bits & kNdLiteBytesOk) != 0;
      if (is_input(r.a)) ++w.inrw;
      if (!bytes || is813(r.key[0])) {
        ++w.readers[kNdG2bRdResolve];
        on_reader(i, r, kNdG2bRdResolve);
        from813.push_back(r.a);
      }
      if (bytes && (r.w & kNdR3ResolveClearColor) && is813(r.key[2])) ++w.clear813;
      if (bytes) {
        int worst = 0;
        touch(other(r.key[0], (r.b0 & 7u) == 4u), worst);
        if (r.w & kNdR3ResolveClearColor) touch(other(r.key[2], false), worst);
        if (r.w & kNdR3ResolveClearDepth) touch(other(r.key[1], true), worst);
        count(worst);
      }
    } else if (kind == NdGmKind::kHandoff) {
      in_run = false;
      const bool bytes = (r.bits & kNdLiteBytesOk) != 0;
      if (bytes && is813(r.key[0])) ++w.write813;  // (a handoff INTO 813 writes it)
      if (produced(r.a)) {
        ++w.readers[kNdG2bRdHandoff];
        on_reader(i, r, kNdG2bRdHandoff);
      }
      if (bytes) count(other(r.key[0], false));
    }
    // (markers and other records do not end a run of the same keys)
  }
  return w;
}

// The verdict of a frame (design 2.4 order). `f` from NdG2bFindT4 with f.why already the gate's result when the
// caller ran NdG2bCompositeGate.
inline NdG2bWhy NdG2bVerdict(const NdG2bFind& f, const NdG2bWindow& w, const NdG2bPresentEnv& env) {
  if (f.why != kNdG2bOk) return f.why;
  if (w.readers[kNdG2bRdResolve] || w.readers[kNdG2bRdSampled] || w.readers[kNdG2bRdHandoff]) return kNdG2bReader813;
  for (uint32_t c = 0; c < kNdG2bBlCount; ++c)
    if (w.blend[c] && !NdG2bBlendRepresentable(NdG2bBlendClass(c)) && c != kNdG2bBlMaskPartial) return kNdG2bBlend;
  if (w.blend[kNdG2bBlMaskPartial] || w.mrt813 || w.clear813 || w.write813 || w.msaa813) return kNdG2bMask;
  if (w.alias) return kNdG2bAlias;
  if (w.inrw) return kNdG2bInputRewritten;
  if (!w.present_shape || !NdG2bPresentEnvOk(env)) return kNdG2bPresent;
  return kNdG2bOk;
}

// One call for both users: find, gate, window, verdict. extra_of(t4) -> NdG2bT4Extra reads T4's own command
// (one command; return NdG2bT4Extra{} when not wanted).
template <typename ExtraOf, typename OnHud, typename OnReader>
inline NdG2bWhy NdG2bDecide(const NdLiteView& v, ExtraOf&& extra_of, const NdG2bPresentEnv& env, NdG2bFind& f,
                            NdG2bWindow& w, OnHud&& on_hud, OnReader&& on_reader) {
  f = NdG2bFindT4(v);
  w = NdG2bWindow{};
  if (f.why == kNdG2bOk) {
    f.why = NdG2bCompositeGate(v.Rec(f.t4), extra_of(f.t4));
    w = NdG2bScanWindow(v, f, on_hud, on_reader);
  }
  return NdG2bVerdict(f, w, env);
}
