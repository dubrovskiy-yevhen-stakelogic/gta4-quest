// The pure part of the sun-shadow tail rewrite (quest/deferred/nd_sh_tail.inc). The tail of the
// shadow chain, after the atlas draws into d0 (D32S8 1280^2):
//   R0  resolve d0 -> texture 13 (depth), with the resolve's own clear of d0 (flags bit 9)
//   SB  shadowsmartblit_vs0 / ps9: one rect-list draw reading 13, writing the R32F alias c14
//   R1  resolve c14 -> texture 15 (the map the sun / forward / particles sample)
// SH1 bits of gta4_quest_nd_sh:
//   1 T5(b): a frame whose atlas is not redrawn (adaptive policy) drops SB and R1 when 15 already
//      holds SB(13) with the same state (DecideTail);
//   2  R1 as an image swap: PlanResolveSwap's "dead after the resolve" rule gains "the next use of
//      c14 is a full overwrite by SB" (FullOverwrite), accepted at the end of the frame only after
//      120 frames in which c14's first touch was always that SB (NdShtStreak);
//   4  R0's d0 clear dropped and kept pending: the first later recorded touch of d0 that is not a
//      full depth+stencil clear gets the clear recorded right before it (NdShtClearOnTouch): exact
//      by construction, also across frames. Two forms: the resolve's own clear (flags bit 9) and,
//      on the headset (r0_flags=0x14, r0_clear=cmd), a separate full kClear of d0 between R0 and SB
//      -- the same rule, the clear command itself is the one kept pending.
// O-SB helpers: NdShtCompareR32 (mode 1, bit-exact 15 before / after the old tail), NdShtCountNan
// (mode 2, NaN poison of c14 before SB: any NaN left in 15 = a texel SB did not overwrite).
//
// std only, every function inline. Included at global scope (tests/nd_sh_tests.cpp) and inside
// namespace rex::graphics::gta4_native (via nd_sh_tail.inc).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#ifndef NDSHT_SH1C_MUTANT  // host-test mutants of the SH1(c) exact relation (tests/run_sh1c_tests.sh); 0 = the real rules
#define NDSHT_SH1C_MUTANT 0
#endif

// ---- switches ---------------------------------------------------------------------------------
// gta4_quest_nd_sh (bit mask, hot reload, latched per frame; PlanResolveSwap reads bit 2 live).
inline constexpr uint32_t kNdShtTailSkip = 0x1u;    // SH1(a) T5(b)
inline constexpr uint32_t kNdShtTailSwap = 0x2u;    // SH1(b) R1 as a swap (full-overwrite rule)
inline constexpr uint32_t kNdShtDeadClear = 0x4u;   // SH1(c) R0's d0 clear pending until a touch
inline constexpr uint32_t kNdShtKnown = 0x7u;
// gta4_quest_nd_sh_probe (bit mask, logging / measurement only).
inline constexpr uint32_t kNdShtProbeChain = 0x1u;   // P-S0: the chain, states, usage, swap rejects
inline constexpr uint32_t kNdShtProbeCensus = 0x2u;  // P-S1: census of the shadow window
inline constexpr uint32_t kNdShtProbeRedraw = 0x4u;  // P-S5: redraw reasons, r, N per redraw
inline constexpr uint32_t kNdShtProbeScope = 0x8u;   // P-S2 / P-S3: E2 / E3 / E4 on shadow draws only
inline constexpr uint32_t kNdShtProbeKnown = 0xFu;

inline constexpr uint32_t kNdShtStreakFrames = 120;  // (b): frames before end-of-frame trust

// The constants of the chain as census #106 / flow_a recorded them (logged by P-S0; the rules
// compare with the values remembered from the previous executed SB, not with these).
inline constexpr uint64_t kNdShtSmartblitPs9 = 0x1FCA44F2E9A03443ull;
inline constexpr uint64_t kNdShtSmartblitVs0 = 0xC195A0A68D7BA860ull;
inline constexpr uint64_t kNdShtZdirVs0 = 0x606CAAE14A8D7016ull;
inline constexpr uint64_t kNdShtZdirVs1 = 0xAD3E412AF420299Aull;
inline constexpr uint32_t kNdShtRectList = 0x08u;  // xenos::PrimitiveType::kRectangleList

inline constexpr uint64_t NdShtMix(uint64_t hash, uint64_t value) {
  uint64_t x = hash ^ (value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x ? x : 1;
}

// ---- the 120-frame rule ---------------------------------------------------------------------------
// One frame at a time: ok extends the run, anything else restarts it.
struct NdShtStreak {
  uint32_t frames = 0;
  void Frame(bool ok) { frames = ok ? (frames < 0xFFFFFFF0u ? frames + 1 : frames) : 0; }
  bool Ready(uint32_t need = kNdShtStreakFrames) const { return frames >= need; }
};

// ---- SH1(b): the full-overwrite predicate on SB ----------------------------------------------------
// What the CPU knows of SB (from its NativeCommand). Coverage of the rect itself is not visible on
// the CPU (VS positions): O-SB mode 2 (NaN poison) is the evidence that the rect covers c14.
struct NdShtSbFacts {
  bool draw = false;
  uint32_t color_mask = 0;     // colour targets bound (bit i = RT i has a handle)
  bool rt0_is_c14 = false;     // RT0 is the memory R1 resolves from (handle or address)
  bool depth_target = false;   // a depth-stencil surface is bound
  bool depth_test = false;     // depth_enable and a function other than ALWAYS (7)
  bool depth_write = false;
  bool stencil = false;        // stencil_enable
  bool blend_rt0 = false;      // blending on RT0
  uint32_t write_mask_rt0 = 0; // colour write mask nibble of RT0
  bool alpha_test = false;
  bool alpha_to_mask = false;
  uint32_t sample_mask = 0xFFFFu;
  uint32_t prim = 0;           // guest primitive type
  uint32_t vertex_count = 0;
  float vp_x = 0, vp_y = 0, vp_w = 0, vp_h = 0;  // viewport (guest pixels)
  uint32_t width = 0, height = 0;                // RT0 logical size
  bool scissor_enable = false;
  int32_t scissor[4] = {0, 0, 0, 0};             // l, t, r, b
};

enum class NdShtSbWhy : uint8_t {
  kOk,
  kNotDraw,
  kTargets,     // another colour target besides RT0, or none
  kNotC14,      // RT0 is not R1's source
  kDepth,       // depth target with a test or a write
  kStencil,
  kBlend,
  kMask,        // RT0 write mask not 0xF
  kAlpha,       // alpha test / alpha-to-mask (fragments may be dropped)
  kSampleMask,
  kPrim,        // not one rect list of 3 vertices
  kViewport,    // the viewport does not cover the surface
  kScissor,     // the scissor cuts the surface
  kCount,
};
inline const char* NdShtSbWhyName(NdShtSbWhy why) {
  constexpr const char* kNames[] = {"ok",    "not-draw", "targets", "not-c14", "depth",
                                    "stencil", "blend",  "mask",    "alpha",   "sample-mask",
                                    "prim",  "viewport", "scissor"};
  const size_t i = size_t(why);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

inline NdShtSbWhy NdShtFullOverwrite(const NdShtSbFacts& f) {
  if (!f.draw) return NdShtSbWhy::kNotDraw;
  if (f.color_mask != 1u) return NdShtSbWhy::kTargets;
  if (!f.rt0_is_c14) return NdShtSbWhy::kNotC14;
  if (f.depth_target && (f.depth_test || f.depth_write)) return NdShtSbWhy::kDepth;
  if (f.stencil) return NdShtSbWhy::kStencil;
  if (f.blend_rt0) return NdShtSbWhy::kBlend;
  if ((f.write_mask_rt0 & 0xFu) != 0xFu) return NdShtSbWhy::kMask;
  if (f.alpha_test || f.alpha_to_mask) return NdShtSbWhy::kAlpha;
  if ((f.sample_mask & 0xFu) != 0xFu) return NdShtSbWhy::kSampleMask;
  if (f.prim != kNdShtRectList || f.vertex_count != 3) return NdShtSbWhy::kPrim;
  if (!(f.vp_x <= 0.0f && f.vp_y <= 0.0f && f.vp_x + f.vp_w >= float(f.width) &&
        f.vp_y + f.vp_h >= float(f.height)) ||
      !f.width || !f.height)
    return NdShtSbWhy::kViewport;
  if (f.scissor_enable &&
      (f.scissor[0] > 0 || f.scissor[1] > 0 || f.scissor[2] < int32_t(f.width) ||
       f.scissor[3] < int32_t(f.height)))
    return NdShtSbWhy::kScissor;
  return NdShtSbWhy::kOk;
}

// ---- SH1(a): T5(b), the tail skip ----------------------------------------------------------------
// Proof ((a)): 15 = SB(13, state). On a frame whose atlas is not redrawn R0 is dropped by the shadow
// window, so 13 holds what it held at the last executed SB; if SB's key (shaders, their captured
// constants, fixed state, primitive, targets, the texture it samples) equals that SB's and 15 / c14
// were not touched by anything else since, SB would write the bits 15 already holds.
struct NdShtTailFacts {
  bool skip_frame = false;        // the atlas is not redrawn this frame (R0 dropped)
  bool shadows_off = false;       // night / interval 0: the chain clears the map instead
  bool diagnostic = false;
  bool chain = false;             // SB recognized and R1 follows it with no draw between
  bool have_last = false;         // an SB + R1 executed before (remembered)
  bool key_equal = false;         // SB key == the last executed SB's
  bool sb_full = false;           // SB satisfies NdShtFullOverwrite (its output must not depend on c14's
                                  // old bits -- blend / partial mask / kill / a viewport or scissor
                                  // smaller than c14 would make SB(13) a function of c14 too)
  bool t13_same = false;          // 13: same generation and image as at the last executed SB
  bool t15_same = false;          // 15: same generation and image as after the last executed R1
  uint64_t writes13_since = 0;    // writes into 13 by anything but R0 since the last executed SB
  uint64_t writes15_since = 0;    // writes of 15 by anything but R1 since the last executed R1
                                  // (touches of c14 do not refuse -- a skip leaves c14 "held",
                                  // NdShtStaleOnTouch repairs 15 -> c14 before its next observing touch)
  bool c14_ok = false;            // c14's surface image exists (the held c14 can be repaired from 15)
  bool r1_plain = false;          // R1 is a plain identity copy of all of c14 into 15 -- colour, no clear of c14
                                  // (flags 0x300), exponent 0, no parameters, level / slice 0, full source rect at
                                  // (0, 0), single-sampled, same format and size: then the old path leaves 15 == c14
                                  // == SB(13) bit for bit and the held c14's repair 15 -> c14 is what the old path
                                  // holds in c14 (a clear-after-copy R1 leaves its clear colour; an exponent or a
                                  // rect does not invert). O-SB mode 3 shows c14 == 15 after R1.
  bool r1_swap_planned = false;   // R1 was planned as a swap (descriptor slots already exchanged)
  bool streak_ready = false;      // 120 frames without a foreign write of 13 / 15
  bool sample = false;            // O-SB mode 1 sample: the old tail is recorded and compared
};

enum class NdShtTailWhy : uint8_t {
  kSkip,         // SB and R1 dropped
  kRedraw,       // the atlas is redrawn: the tail runs
  kOff,
  kDiag,
  kNoChain,
  kNoLast,
  kKey,
  k13,
  k15,
  kWrites13,
  kWrites15,     // a foreign write of 15 since the last executed R1 (was "touches" of c14 too)
  kC14,          // c14's image is missing (the held c14 could not be repaired)
  kR1,           // R1 is not a plain identity copy (NdShtTailFacts::r1_plain)
  kNotFull,      // SB is not a full overwrite of c14 (its output would depend on c14's old bits)
  kSwapPlanned,  // PlanResolveSwap exchanged the slots before the decision: the tail must run
  kStreak,
  kSample,       // would skip; recorded for O-SB mode 1
  kCount,
};
inline const char* NdShtTailWhyName(NdShtTailWhy why) {
  constexpr const char* kNames[] = {"skip",    "redraw",   "off",      "diag",         "no-chain",
                                    "no-last", "key",      "t13",      "t15",          "writes13",
                                    "writes15", "c14",     "r1",       "not-full",     "swap-planned",
                                    "streak",   "sample"};
  const size_t i = size_t(why);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

inline NdShtTailWhy NdShtDecideTail(const NdShtTailFacts& f) {
  if (f.diagnostic) return NdShtTailWhy::kDiag;
  if (f.shadows_off) return NdShtTailWhy::kOff;
  if (!f.skip_frame) return NdShtTailWhy::kRedraw;
  if (!f.chain) return NdShtTailWhy::kNoChain;
  if (!f.have_last) return NdShtTailWhy::kNoLast;
  if (!f.key_equal) return NdShtTailWhy::kKey;
  if (!f.t13_same) return NdShtTailWhy::k13;
  if (!f.t15_same) return NdShtTailWhy::k15;
  if (f.writes13_since) return NdShtTailWhy::kWrites13;
  if (f.writes15_since) return NdShtTailWhy::kWrites15;
  if (!f.c14_ok) return NdShtTailWhy::kC14;
  if (!f.r1_plain) return NdShtTailWhy::kR1;
  if (!f.sb_full) return NdShtTailWhy::kNotFull;
  if (f.r1_swap_planned) return NdShtTailWhy::kSwapPlanned;
  if (!f.streak_ready) return NdShtTailWhy::kStreak;
  if (f.sample) return NdShtTailWhy::kSample;
  return NdShtTailWhy::kSkip;
}

// SB's key in parts (the key differed on every held frame -- why=key 196/300 -- because it mixed the
// constant banks' identities, a whole-bank hash or the address of a lazily hashed version, new every frame).
// Now each part is content: the constants SB's shaders read (the upload prefix), the booleans, the fixed
// state, the draw, 13 and its fetch words, the vertex data, other sampled textures (none expected: a nonce
// then, never equal), R1's parameters. A mismatch is logged per part (sh-tail keydiff=[...]).
enum class NdShtKeyPart : uint8_t {
  kShaders, kVsConst, kPsConst, kBools, kFixed, kDraw, kT13, kVb, kTex, kR1, kCount,
};
inline const char* NdShtKeyPartName(NdShtKeyPart part) {
  constexpr const char* kNames[] = {"shaders", "vs_const", "ps_const", "bools", "fixed",
                                    "draw",    "t13",      "vb",       "tex",   "r1"};
  const size_t i = size_t(part);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}
struct NdShtKey {
  std::array<uint64_t, size_t(NdShtKeyPart::kCount)> part{};
  uint64_t Hash() const {
    uint64_t h = 0x5B1;
    for (uint64_t p : part) h = NdShtMix(h, p);
    return h;
  }
  uint64_t& operator[](NdShtKeyPart p) { return part[size_t(p)]; }
};
// Bit i set = part i differs.
inline uint32_t NdShtKeyDiff(const NdShtKey& a, const NdShtKey& b) {
  uint32_t mask = 0;
  for (size_t i = 0; i < a.part.size(); ++i)
    if (a.part[i] != b.part[i]) mask |= 1u << i;
  return mask;
}

// Touches of 13 / c14 / 15 by anything but the chain (diagnostics, sh-tail fk=[...] and sh-touch lines).
//   w13 / w15  a resolve writing texture 13 / 15: refuses T5(b) (13 / 15 hold other bits) and the streak;
//   c14        the same surface handle as c14 (the same image): T5(b) / the swap repair 15 -> c14 first;
//   alias      another handle with c14's placement key (may materialize from c14): the same as c14;
//   addr       another handle with c14's `address` word only (2 resolves + 2 draws per frame): another
//              image and another placement key, so no data path to c14's bits -- not a touch.
enum class NdShtFk : uint8_t { kW13, kW15, kC14, kAlias, kAddr, kCount };
inline const char* NdShtFkName(NdShtFk k) {
  constexpr const char* kNames[] = {"w13", "w15", "c14", "alias", "addr"};
  const size_t i = size_t(k);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}
// How a surface relates to c14 (NdShtC14Relation in nd_sh_tail.inc; images are keyed by handle).
enum class NdShtRel : uint8_t { kNone, kSame, kAlias, kAddrOnly };
inline NdShtRel NdShtRelate(bool same_handle, bool same_key, bool same_address) {
  if (same_handle) return NdShtRel::kSame;
  if (same_key) return NdShtRel::kAlias;
  if (same_address) return NdShtRel::kAddrOnly;
  return NdShtRel::kNone;
}

// ---- SH1(c): R0's d0 clear, pending ---------------------------------------------------------------
// After R0 records without its d0 clear, the clear is "pending". Every later recorded command that
// touches d0 (same handle / address / EDRAM base as a depth target, a resolve from it) decides:
//   a full depth + stencil clear of d0  -> the pending clear was dead (nothing read d0 in between);
//   a release of d0                     -> forgotten (the content dies with the surface);
//   anything else                       -> the pending clear is recorded right before it (repair).
// Nothing ever observes d0 without the clear, so the rule is exact whatever the next frames do.
enum class NdShtTouch : uint8_t { kFullClearDS, kRelease, kOther };
enum class NdShtClearAct : uint8_t { kNone, kDead, kForget, kRepair };
struct NdShtPendingClear {
  bool pending = false;
  uint64_t dropped = 0, dead = 0, forgotten = 0, repaired = 0;
  void Drop() {
    pending = true;
    ++dropped;
  }
};
inline NdShtClearAct NdShtClearOnTouch(NdShtPendingClear& p, NdShtTouch touch) {
  if (!p.pending) return NdShtClearAct::kNone;
  p.pending = false;
  switch (touch) {
    case NdShtTouch::kFullClearDS: ++p.dead; return NdShtClearAct::kDead;
    case NdShtTouch::kRelease: ++p.forgotten; return NdShtClearAct::kForget;
    default: ++p.repaired; return NdShtClearAct::kRepair;
  }
}
// ClearCommand flags (graphics_system.cpp RecordClear): bits 0..3 colour targets, 0x10 depth,
// 0x20 stencil. Full: depth and stencil (when the surface has stencil) over the whole surface.
inline bool NdShtFullDepthStencilClear(uint32_t flags, int32_t left, int32_t top, int32_t right,
                                      int32_t bottom, uint32_t width, uint32_t height,
                                      bool has_stencil) {
  if (!(flags & 0x10u)) return false;
  if (has_stencil && !(flags & 0x20u)) return false;
  return left <= 0 && top <= 0 && right >= int32_t(width) && bottom >= int32_t(height);
}

// ---- SH1(c) exact relation (gta4_quest_sh1c bit 1) --------------------------------------
// bit 4 dropped the post-R0 kClear 113 times and repaired it 113 times. The old relation (NdShtDepthAlias in
// nd_sh_tail.inc) takes as a touch of d0 any depth surface with d0's guest `address` word (the depth info word: EDRAM
// base | format; every D24S8 depth at EDRAM base 0 has it), with d0's `base` word and size, or d0's placement key read
// as depth (undecodable = equal) -- the next pass's depth clear after R1 (another handle) repairs at once.
// The renderer's data paths to d0's bits (graphics_system.cpp): surface images are cached per handle AND descriptor
// (GetOrCreateSurfaceImage), and another handle reaches d0's image only as the placement owner of an EQUAL decodable
// GuestPlacementKey (FindPlacementOwner: tiles, pitch, sample size, depth / colour). So the exact relation:
//   kSame          the same handle, the same descriptor (d0's image)                         touch; a full D+S clear = dead
//   kSameOtherDesc the same handle, another descriptor (another cached image of the handle)  touch (never dead)
//   kKey           another handle, a decodable depth view with d0's placement key           touch
//   kKeyUnknown    another handle, an undecodable view with d0's EDRAM base tiles            touch (conservative)
//   kColourKey     a colour view (resolve source) that only the old "read as depth" key matched: no path (colour key)
//   kAddrOnly      another handle, only d0's `address` word                                  no touch
//   kBaseOnly      another handle, only d0's `base` word and size (other tiles = other key)  no touch
//   kNone          none of these
// The old relation is NdShtD0Old (every rel but kNone); exact = NdShtD0IsTouch.
enum class NdShtD0Rel : uint8_t { kNone, kSame, kSameOtherDesc, kKey, kKeyUnknown, kColourKey, kAddrOnly, kBaseOnly, kCount };
inline const char* NdShtD0RelName(NdShtD0Rel rel) {
  constexpr const char* kNames[] = {"none", "same", "desc", "key", "keyunk", "ckey", "addr", "base"};
  const size_t i = size_t(rel);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}
// What the hook knows of a surface d against the pending clear's d0 (nd_sh_tail.inc NdShtD0Relation fills it).
struct NdShtD0Facts {
  bool valid = false;            // both handles non-zero
  bool same_handle = false;
  bool same_desc = false;        // SurfaceDescriptorsEqual(d, d0's descriptor)
  bool depth_view = true;        // d is bound / resolved as depth (a colour resolve source: false)
  bool same_tiles = false;       // (address ^ d0.address) & 0x7FF == 0 (EDRAM base tiles, the key's first part)
  bool decodable = false;        // both views decode (DecodeGuestSurfaceView) -- as depth for the old key
  bool key_equal = false;        // the decoded keys are equal (as depth: the old NdShtSameKey)
  bool same_address = false;     // d.address != 0 && d.address == d0.address
  bool same_base_size = false;   // d.base == d0.base && same width / height
};
inline NdShtD0Rel NdShtD0Relate(const NdShtD0Facts& f) {
  if (!f.valid) return NdShtD0Rel::kNone;
#if NDSHT_SH1C_MUTANT == 1  // (host-test mutant: the handle is not enough, the descriptor decides alone)
  if (f.same_desc) return NdShtD0Rel::kSame;
#else
  if (f.same_handle) return f.same_desc ? NdShtD0Rel::kSame : NdShtD0Rel::kSameOtherDesc;
#endif
  if (f.same_tiles && (!f.decodable || f.key_equal)) {
    if (!f.depth_view) return NdShtD0Rel::kColourKey;
    return f.decodable ? NdShtD0Rel::kKey : NdShtD0Rel::kKeyUnknown;
  }
  if (f.same_address) return NdShtD0Rel::kAddrOnly;
  if (f.same_base_size) return NdShtD0Rel::kBaseOnly;
  return NdShtD0Rel::kNone;
}
// The old relation (NdShtDepthAlias): every match is a touch.
inline bool NdShtD0Old(NdShtD0Rel rel) { return rel != NdShtD0Rel::kNone; }
// The exact relation: only a data path to d0's image is a touch.
inline bool NdShtD0IsTouch(NdShtD0Rel rel) {
  switch (rel) {
    case NdShtD0Rel::kSame:
    case NdShtD0Rel::kSameOtherDesc:
    case NdShtD0Rel::kKey:
#if NDSHT_SH1C_MUTANT != 2  // (mutant: an undecodable alias is no touch)
    case NdShtD0Rel::kKeyUnknown:
#endif
      return true;
#if NDSHT_SH1C_MUTANT == 3  // (mutant: the address word alone is a touch again = the relation)
    case NdShtD0Rel::kAddrOnly:
      return true;
#endif
    default:
      return false;
  }
}
// A clear touching d0 (the relation already says it touches): a full depth + stencil clear makes the pending clear dead
// only on d0's own image -- old: the same handle; exact: the same handle AND descriptor (kSame). sentinel (gta4_quest_sh1c
// bit 2, the counters' negative control): never dead (the clear is repaired before, the picture stays the old order).
inline NdShtTouch NdShtD0ClearTouch(NdShtD0Rel rel, bool full, bool exact, bool sentinel) {
  if (sentinel || !full) return NdShtTouch::kOther;
#if NDSHT_SH1C_MUTANT == 4  // (mutant: another descriptor of the handle settles it dead)
  return rel == NdShtD0Rel::kSame || rel == NdShtD0Rel::kSameOtherDesc ? NdShtTouch::kFullClearDS : NdShtTouch::kOther;
#else
  if (exact) return rel == NdShtD0Rel::kSame ? NdShtTouch::kFullClearDS : NdShtTouch::kOther;
  return rel == NdShtD0Rel::kSame || rel == NdShtD0Rel::kSameOtherDesc ? NdShtTouch::kFullClearDS : NdShtTouch::kOther;
#endif
}
// kSame (handle + SurfaceDescriptorsEqual) is not "the same VkImage" -- the image cache also keys the host sample
// count, the physical size (virtual registry) and reflection registration. In the exact mode a dead settle also needs
// the clear's image to be the image the pending clear was dropped from (nd_sh_tail.inc: a lookup of the clear target
// with d0's 1x guest samples, i.e. the image ResolveRenderingTarget gives the clear); otherwise the pending clear is
// repaired first. The earlier path (exact = false) is unchanged.
inline NdShtTouch NdShtD0DeadImage(NdShtTouch t, bool exact, bool same_image) {
#if NDSHT_SH1C_MUTANT == 5  // (host-test mutant: the image identity is not checked)
  (void)exact, (void)same_image;
  return t;
#else
  return exact && t == NdShtTouch::kFullClearDS && !same_image ? NdShtTouch::kOther : t;
#endif
}
// Kinds of the touch that settles a pending clear (the sh1c line's rep=[kind/rel:N]). (exact mode only,
// gta4_quest_sh1c != 0): rclear = a resolve that clears the BOUND depth (flags bit 9, RecordResolveClears clears
// pipeline_state->depth_stencil, not the source), handoff = kDepthSurfaceHandoff's source / destination, m53 = a split
// capture that snapshots d0 and drops R0.
enum class NdShtD0Kind : uint8_t { kWin, kSb, kDraw, kClear, kR0, kResolve, kRelease, kRClear, kHandoff, kM53, kCount };
inline const char* NdShtD0KindName(NdShtD0Kind k) {
  constexpr const char* kNames[] = {"win", "sb", "draw", "clear", "r0", "resolve", "release", "rclear", "handoff", "m53"};
  const size_t i = size_t(k);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}
// gta4_quest_sh1c bits.
inline constexpr uint32_t kNdSh1cExact = 0x1u;     // the exact relation (NdShtD0IsTouch / kSame + d0's image for dead)
inline constexpr uint32_t kNdSh1cSentinel = 0x2u;  // negative control of the counters: a full clear is no dead settle
inline constexpr uint32_t kNdSh1cPoison = 0x4u;    // the dropped clear writes 0.5 / 0xA5 into d0 instead of nothing (a
                                                   // reader of d0 before the settle sees garbage)
inline constexpr uint32_t kNdSh1cWitnessNeg = 0x8u;  // negative control of the witness: after every drop one forced
                                                     // lookup of d0's image by key and one by handle (must count)
inline constexpr uint32_t kNdSh1cKnown = 0xFu;
// the image witness (nd_sh_tail.inc NdSh1cWitnessHit). While a kClear-form clear is pending with gta4_quest_sh1c != 0,
// every use of d0's IMAGE (pointer + lifetime id) that is not the settling command's is counted
// blind: mark = MarkNativeSurfaceImageUsed (every GetOrCreateSurfaceImage cache hit -- BeginRendering attachments via
// ResolveRenderingTarget, RecordResolve's source, RecordResolveClears' target, the depth handoff -- and the target memo),
// owner = FindPlacementOwner returning d0's image (another handle reaching d0 by its placement key).
enum class NdSh1cSite : uint8_t { kMark, kOwner, kCount };
inline const char* NdSh1cSiteName(NdSh1cSite k) {
  constexpr const char* kNames[] = {"mark", "owner"};
  const size_t i = size_t(k);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

// ---- SH1(b) exact: the swapped-out c14 ---------------------------------------
// After R1 executes as a swap, the c14 surface holds 15's OLD image and texture 15 holds the bits the
// old path (a copy) leaves in c14. The planner's 120-frame streak only TRUSTS that c14's next use is a
// full-overwrite SB. This rule makes it exact: the first later recorded touch of c14 decides
//   the chain's SB with NdShtFullOverwrite == ok -> the old bits are dead (SB writes all of c14 unread);
//   a release of c14                           -> forgotten (the content dies with the surface);
//   anything else (a read, a partial write, an EDRAM alias, another SB, a write of 15 that would destroy
//   the only copy) -> 15 is copied back into c14 right before it (repair).
// Nothing ever observes c14's swapped-out bits, so the swap is exact in every frame; the rect's coverage
// (SB writes ALL of c14) stays the one CPU-invisible premise, shown by O-SB mode 2.
// The same rule holds c14 after a T5(b) skip (Hold): the old path would have left SB(13) = 15's bits in c14,
// the skip leaves whatever c14's image holds (another pass may have drawn into the same handle since the last
// executed SB); the first observing touch gets 15 -> c14 first. kFullClear: a clear of all of c14's colour (the
// same handle) overwrites it unread, like a full-overwrite SB.
enum class NdShtC14Touch : uint8_t { kFullSb, kOther, kWrite15, kRelease, kFullClear };
enum class NdShtC14Act : uint8_t { kNone, kDead, kRepair, kForget };
struct NdShtStaleC14 {
  bool stale = false;
  uint64_t swaps = 0, holds = 0, dead = 0, repaired = 0, forgotten = 0;
  void Swap() {
    stale = true;
    ++swaps;
  }
  void Hold() {
    stale = true;
    ++holds;
  }
};
inline NdShtC14Act NdShtStaleOnTouch(NdShtStaleC14& c, NdShtC14Touch touch) {
  if (!c.stale) return NdShtC14Act::kNone;
  c.stale = false;
  switch (touch) {
    case NdShtC14Touch::kFullSb:
    case NdShtC14Touch::kFullClear: ++c.dead; return NdShtC14Act::kDead;
    case NdShtC14Touch::kRelease: ++c.forgotten; return NdShtC14Act::kForget;
    default: ++c.repaired; return NdShtC14Act::kRepair;
  }
}

// ---- O-SB comparisons -----------------------------------------------------------------------------
struct NdShtDiff {
  uint64_t px = 0;       // texels compared
  uint64_t diff = 0;     // texels whose 32 bits differ
  uint64_t nan = 0;      // NaN texels (any payload) in the second image (mode 2: in `a`)
  int32_t first_x = -1, first_y = -1;
  int32_t bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;  // bounding box of the differing texels
  uint32_t max_ulp = 0;  // largest |a - b| in float ulps over the differing finite texels
};
inline bool NdShtIsNan(uint32_t bits) { return (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x7FFFFFu); }
inline uint32_t NdShtUlp(uint32_t a, uint32_t b) {
  // Ordered integer map of IEEE floats (negative values flipped).
  const auto key = [](uint32_t v) -> int64_t {
    return (v & 0x80000000u) ? -int64_t(v & 0x7FFFFFFFu) : int64_t(v);
  };
  const int64_t d = key(a) - key(b);
  const uint64_t m = uint64_t(d < 0 ? -d : d);
  return m > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(m);
}
inline void NdShtNoteDiff(NdShtDiff& d, uint32_t x, uint32_t y) {
  if (d.first_x < 0) {
    d.first_x = int32_t(x);
    d.first_y = int32_t(y);
    d.bx0 = d.bx1 = int32_t(x);
    d.by0 = d.by1 = int32_t(y);
  } else {
    d.bx0 = std::min(d.bx0, int32_t(x));
    d.by0 = std::min(d.by0, int32_t(y));
    d.bx1 = std::max(d.bx1, int32_t(x));
    d.by1 = std::max(d.by1, int32_t(y));
  }
}
// Two R32 images (4 bytes per texel, row pitch in bytes), bit for bit.
inline NdShtDiff NdShtCompareR32(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                               size_t pitch) {
  NdShtDiff d;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* ra = a + size_t(y) * pitch;
    const uint8_t* rb = b + size_t(y) * pitch;
    if (std::memcmp(ra, rb, size_t(width) * 4) == 0) {
      d.px += width;
      continue;
    }
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t va, vb;
      std::memcpy(&va, ra + size_t(x) * 4, 4);
      std::memcpy(&vb, rb + size_t(x) * 4, 4);
      ++d.px;
      if (va == vb) continue;
      ++d.diff;
      NdShtNoteDiff(d, x, y);
      if (!NdShtIsNan(va) && !NdShtIsNan(vb)) d.max_ulp = std::max(d.max_ulp, NdShtUlp(va, vb));
    }
  }
  return d;
}
// NaN texels of one R32 image (mode 2: c14 was poisoned with a NaN before SB).
inline NdShtDiff NdShtCountNan(const uint8_t* a, uint32_t width, uint32_t height, size_t pitch) {
  NdShtDiff d;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* row = a + size_t(y) * pitch;
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t v;
      std::memcpy(&v, row + size_t(x) * 4, 4);
      ++d.px;
      if (!NdShtIsNan(v)) continue;
      ++d.nan;
      NdShtNoteDiff(d, x, y);
    }
  }
  return d;
}

// O-SB sample kinds and verdicts:
//   held     mode 1 on a frame bit 1 would skip: 15 before the old tail (what the skip leaves) vs
//            after it; PASS = 0 differing texels;
//   redraw   mode 1 capture on a redrawn frame (control): with the atlas changed (motion) the
//            capture must see a difference -- `seen` -- else `same` (a static scene is not a fault);
//   swap     mode 2: c14 poisoned with NaN before SB, 15 after R1 (swap or copy); PASS = no NaN;
//   neg      the negative controls (gta4_quest_sh_tail_oracle_neg 1): held = 13 cleared before SB,
//            swap = c14 poisoned after SB; each MUST be DIFF (else the oracle is blind: BLIND).
//   c14      mode 3 (the held / clean c14 is not seen by modes 1 / 2, whose samples run
//            the old tail): c14 vs 15 bit for bit, at = r1: right after an executed copy R1 (the premise
//            r1_plain stands for: the old path leaves c14 == 15, so a repair 15 -> c14 is what it holds);
//            at = sb: at a frame T5(b) skips with a CLEAN c14 (no hold), before the (dropped) SB -- the
//            c14_dirty bookkeeping claims c14 still holds 15's bits. PASS = equal; negative control (at = sb
//            only): c14 NaN-poisoned before the capture (the frame then runs the old tail) -> must DIFF.
enum class NdShtOsbKind : uint8_t { kHeld, kRedraw, kSwap, kC14 };
inline const char* NdShtOsbKindName(NdShtOsbKind kind) {
  switch (kind) {
    case NdShtOsbKind::kHeld: return "held";
    case NdShtOsbKind::kRedraw: return "redraw";
    case NdShtOsbKind::kC14: return "c14";
    default: return "swap";
  }
}
inline const char* NdShtOsbVerdict(NdShtOsbKind kind, bool neg, const NdShtDiff& d, uint64_t expect_px) {
  if (d.px != expect_px) return "INVALID";
  const bool differs = kind == NdShtOsbKind::kSwap ? d.nan != 0 : d.diff != 0;
  if (kind == NdShtOsbKind::kRedraw) return differs ? "seen" : "same";
  if (neg) return differs ? "DIFF(neg-ok)" : "BLIND";
  return differs ? "DIFF" : "PASS";
}
