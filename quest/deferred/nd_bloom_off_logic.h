// Bloom off (design: the bloom-off analysis): the pure decisions of gta4_quest_bloom_off. Standalone (std only +
// nd_cmd_lite.h): included by nd_bloom_off.inc inside rex::graphics::gta4_native and by the host test
// tests/nd_bloom_off_tests.cpp.
//
// THE TERM. Both gameplay composites (7756A65D296806FF, 5D2A71133DA823F7; their HLSL overrides in
// assets/shader_overrides/depth_of_field) add B = max(bloom * Exposure.x - threshold, 0) * BloomIntensity
// (ToneMapParams.z) to the exposed scene before the tone map. Mode 1 drops B in the override (shared key bit 8 of
// split_postfx_applied, decoded in the HLSL): the title's sum is computed unchanged and then replaced by a select with
// the exposed scene alone, so an inf / NaN bloom texel cannot leak, and with the bit clear the select returns the
// title's sum (mode 0: the same arithmetic as HEAD; no new branch, one load of the mode). Tone map, exposure (AdapLum
// 868), ColorShift, desat / contrast / gamma, ColorCorrect, FusionToneMap, DoF switches are untouched. The image equals
// the game with BloomIntensity 0 (FusionFix PREF_BLOOM off does the same).
//
// THE CHAIN: ... c851 (booster, writes S851) -> resolve S851 -> T852 -> [luminance: materialize 851->853, c853, 853 ->
// 854, pyramid, adaptation -> 868] -> materialize 853 -> 850 at the first blur's scope begin -> B1 blurX (writes S850,
// samples T852) -> X1 resolve S850 -> T869 -> B2 blurY (writes S850, samples T869) -> X2 resolve S850 -> T869 ->
// composite (stage 3 = T869 = BloomSampler, stage 4 = 868).
// Mode 2 does not record B1, X1, B2, X2 on windowed frames (NdBloomFindRoles finds them by their resource roles; the
// blur PS hashes are a secondary gate). B1's scope begin is kept as a host step: S850 is materialized from its
// placement owner (853) exactly as the B1 scope would, and claimed (nd_bloom_off.inc).
//
// EXACTNESS OF MODE 2 (vs mode 1, the reference; both eyes):
//   * the composite of the frame: B = 0 whatever T869 holds (assignment), so T869's content is irrelevant to it;
//   * T869's other readers: none (census: the draws sampling T869 are exactly B2 and the composite, the composite
//     only at stage 3; no handoff reads it) - a draw before X1 would read the previous frame's T869: refused;
//   * S850 after the frame: the next frame's c851 attaches S851, which is materialized from S850 (EDRAM placement
//     owner; flow "C copy 850 851"), then c851 (opaque: no blend, no alpha test, write mask 0xF) overwrites its eye
//     window W'. Reference S850 = blur output inside W (the blurs' eye scopes are clamped to this frame's window W) and
//     the materialized content outside W; mode 2 S850 = the materialized content everywhere. They differ only inside
//     W, which W' covers when the next frame is a whole-eye frame or has the same windows. So mode 2 skips only on
//     windowed frames (NdBloomDecide); a window rectangle change is not predictable (eye_window_margin, FOV) and is
//     counted (win_moved) when it happens after a skipped frame. The oracle (nd_bloom_off.inc) measures exactly this
//     certificate: P = S850 right after the materialization, R = S850 after X2 (reference frame), A = S851 after the
//     next frame's c851: EXACT iff P == A outside W' (both eyes, every texel).
//   * every 32nd frame at most is a reference frame anyway (kNdBloomMaxRun): the dead-image skip (kIdle 120 frames)
//     never sees T852 / T869 unconsumed.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include "nd_cmd_lite.h"

// ---- modes, cvar bits ------------------------------------------------------------------------------------------
inline constexpr uint32_t kNdBloomOff = 0;      // gta4_quest_bloom_off 0: today (byte-identical)
inline constexpr uint32_t kNdBloomZero = 1;     // 1: B = 0 in the composite (passes still run: the reference)
inline constexpr uint32_t kNdBloomSkip = 2;     // 2: 1 + the bloom-only passes not recorded on windowed frames
inline constexpr uint32_t kNdBloomGuest = 3;    // 3: the title takes its own no-bloom branch (BloomIntensity 0 for the
                                                //    post-fx routine: quest/title/nd_bloom_guest.h); the host runs
                                                //    mode 1 (NdBloomHostMode: B = 0 by the key bit)
inline constexpr uint8_t kNdBloomKeyBit = 8;    // shared key split_postfx_applied |= 8 (HLSL: m >= 8 -> B = 0)
inline constexpr uint32_t kNdBloomNegWhole = 1; // gta4_quest_bloom_off_neg 1: P vs R over the whole image
inline constexpr uint32_t kNdBloomNegShrink = 2;// 2: the verdict region W' shrunk by kNdBloomNegShrinkPx
inline constexpr uint32_t kNdBloomNegShrinkPx = 8;
inline constexpr uint32_t kNdBloomNegWholeFrame = 3;  // 3: P / R on a WHOLE-EYE frame (mode 2 never skips one), A on
                                                      //    the next (windowed) frame: P != A outside W' expected
inline constexpr uint32_t kNdBloomPlanEvery1 = 64;    // mode 1 plans every 64th frame (statistics / plan line only)
inline constexpr uint32_t kNdBloomMaxRun = 31;  // consecutive skipped frames before a reference frame
inline constexpr uint32_t kNdBloomWinOn = 1;    // quest_stereo::NdEyeWindowFrame bit (kNdR3WinOn)
inline constexpr uint32_t kNdBloomWinChanged = 8;  // (kNdR3WinChanged)

// ---- shader hashes ---------------------------------------------------------------------------------------------
inline constexpr uint64_t kNdBloomComp7756 = 0x7756A65D296806FFull;
inline constexpr uint64_t kNdBloomComp5D2A = 0x5D2A71133DA823F7ull;
inline bool NdBloomCovered(uint64_t ps) { return ps == kNdBloomComp7756 || ps == kNdBloomComp5D2A; }
// Composites with a BloomSampler whose override has no bloom-off switch (shader_overrides/depth_of_field/composite_*;
// never seen in gameplay logs): a frame drawing one of them is logged ("uncovered") and never skipped.
inline bool NdBloomUncovered(uint64_t ps) {
  switch (ps) {
    case 0x069287E9B706AA14ull: case 0x2EAEDEB9125948C2ull: case 0x53906ADBE74441C6ull: case 0x54FABC991DB485C8ull:
    case 0x6533D90E6317B046ull: case 0x8F2ECB251AE7FE9Aull: case 0x9568A3A7BD3CDE18ull: case 0x9649029E1999BEA9ull:
    case 0xB44879A571332324ull: case 0xCC0C2F3146CCC96Eull: case 0xFE2FC0894C018D11ull:
      return true;
    default:
      return false;
  }
}
// The separable blur pixel shaders: a gate behind the resource roles, not yet confirmed on the headset (the plan line
// prints b1_ps / b2_ps and ps_set=; gta4_quest_bloom_off_ps_any 1 lifts the gate). Two candidate sets are accepted:
//   set 1: E74BFC50127AFED3 / 86CB9F8D0850ABE3 = rage_postfx PS_BlurX / PS_BlurY (rage_postfx_ps8 / ps9): the override
//          manifest's bloom/rage_postfx_scalable_bloom.hlsl BLOOM_HORIZONTAL / BLOOM_VERTICAL
//          (assets/shader_overrides/manifest.json, ModernShaderFamily::kBloom in modern_shader_policy.h);
//   set 2: 79FF334725C138CD / D1EA20F396DD0F4D = rage_postfx_e2 (7 taps, weights .7 .8 .9 1 .9 .8 .7 / 5.8; SPIR-V).
inline constexpr uint64_t kNdBloomBlurX1 = 0xE74BFC50127AFED3ull, kNdBloomBlurY1 = 0x86CB9F8D0850ABE3ull;
inline constexpr uint64_t kNdBloomBlurX2 = 0x79FF334725C138CDull, kNdBloomBlurY2 = 0xD1EA20F396DD0F4Dull;
// 1 / 2: the set of a known blur PS, 0: unknown.
inline uint32_t NdBloomBlurSet(uint64_t ps) {
  if (ps == kNdBloomBlurX1 || ps == kNdBloomBlurY1) return 1;
  if (ps == kNdBloomBlurX2 || ps == kNdBloomBlurY2) return 2;
  return 0;
}
inline bool NdBloomBlurPs(uint64_t ps) { return NdBloomBlurSet(ps) != 0; }
inline constexpr uint32_t kNdBloomStage = 3;  // BloomSampler (SharedConstants + 12 in both overrides)

// ---- refusal reasons (logged rej_<name>) ------------------------------------------------------------------------
enum NdBloomRej : uint32_t {
  kNdBloomRejOk = 0,
  kNdBloomRejNoComp,     // no covered composite in the frame
  kNdBloomRejUncovered,  // the frame's bloom composite has no override switch
  kNdBloomRejCompTex,    // the composite has no texture at stage 3
  kNdBloomRejWriters,    // T869 is not written by exactly two resolves before the composite
  kNdBloomRejSrc,        // X1 / X2: no bytes, clear flags, different sources
  kNdBloomRejB2,         // no single draw between X1 and X2 writing S850 and sampling T869
  kNdBloomRejB1,         // the last S850 command before X1 is not a draw writing S850 (or it samples T869)
  kNdBloomRejT852,       // B1 does not sample exactly one texture
  kNdBloomRejX852,       // T852 has no writer resolve before B1
  kNdBloomRejD851,       // no draw writing S851 before X852, or it is not opaque
  kNdBloomRejD851First,  // S851 is touched before c851 in the frame
  kNdBloomRejReaders,    // T869 has a reader other than B2 and the composite at stage 3
  kNdBloomRejS850,       // another command touches S850 between B1 and the frame end
  kNdBloomRejPs,         // a blur's PS is not a known blur (gate)
  kNdBloomRejAlias,      // a draw / clear between B1 and X2 attaches another surface on S850's EDRAM base (the
                         // reference B2 would re-materialize S850 from that owner; mode 2 keeps B1's content)
  kNdBloomRejCount
};
inline constexpr const char* kNdBloomRejNames[kNdBloomRejCount] = {
    "ok", "no_comp", "uncovered", "comp_tex", "writers", "src", "b2", "b1", "t852", "x852", "d851", "d851_first",
    "readers", "s850", "ps", "alias"};

// Why a frame with roles is not skipped (logged ref_<name>).
enum NdBloomRef : uint32_t {
  kNdBloomRefSkip = 0,  // (skipped)
  kNdBloomRefMode,      // mode < 2
  kNdBloomRefRoles,     // roles refused (rej_*)
  kNdBloomRefE9,        // gta4_quest_nd_post2 is on (E9 renames the same copies)
  kNdBloomRefCover,     // the composite's key bit would not apply (composite_filter >= 2 / temporal composite)
  kNdBloomRefWhole,     // whole-eye frame, or no stereo windows (bits 0)
  kNdBloomRefRun,       // kNdBloomMaxRun skipped frames in a row: a reference frame
  kNdBloomRefOracle,    // the oracle's reference frame
  kNdBloomRefCount
};
inline constexpr const char* kNdBloomRefNames[kNdBloomRefCount] = {"skip",  "mode",  "roles", "e9",
                                                                   "cover", "whole", "run",   "oracle"};

// ---- record helpers ----------------------------------------------------------------------------------------------
// Guest memory identity of two surface keys (NdBcrSame): same handle, or same non-zero address word.
inline bool NdBloomSame(const NdLiteKey& a, const NdLiteKey& b) {
  return a.handle && b.handle && (a.handle == b.handle || (a.address && a.address == b.address));
}
inline bool NdBloomIsDraw(const NdCmdLite& r) { return NdGmKind(r.kind) == NdGmKind::kDraw; }
// Does record r touch surface s (any attachment / resolve source / clear target / handoff destination)? Records
// without the facts (draw / clear without a pipeline state, resolve / handoff without bytes) touch everything; a kind
// kOther never touches a surface key (it has none; the texture lock / temporal commands touch textures).
inline bool NdBloomTouches(const NdLiteView& v, const NdCmdLite& r, const NdLiteKey& s) {
  switch (NdGmKind(r.kind)) {
    case NdGmKind::kDraw:
    case NdGmKind::kClear:
      if (!(r.bits & kNdLiteHasPs)) return true;
      for (uint32_t k = 0; k < 5; ++k)
        if (r.key[k] && NdBloomSame(v.Key(r.key[k]), s)) return true;
      return false;
    case NdGmKind::kResolve:
      if (!(r.bits & kNdLiteBytesOk)) return true;
      for (uint32_t k = 0; k < 3; ++k)
        if (r.key[k] && NdBloomSame(v.Key(r.key[k]), s)) return true;
      return false;
    case NdGmKind::kHandoff:
      return !(r.bits & kNdLiteBytesOk) || (r.key[0] && NdBloomSame(v.Key(r.key[0]), s));
    default:
      return false;
  }
}
// Colour target 0 of a draw with a pipeline state is s.
inline bool NdBloomWrites(const NdLiteView& v, const NdCmdLite& r, const NdLiteKey& s) {
  return NdBloomIsDraw(r) && (r.bits & kNdLiteHasPs) && r.key[1] && NdBloomSame(v.Key(r.key[1]), s);
}
// The generation r samples at `stage` (0: none).
inline uint64_t NdBloomStageGen(const NdLiteView& v, const NdCmdLite& r, uint32_t stage) {
  if (stage >= 32 || !(r.tex_mask >> stage & 1u)) return 0;
  return v.Gen(size_t(r.tex_off) + uint32_t(std::popcount(r.tex_mask & ((1u << stage) - 1u))));
}
// Stages of r sampling generation g (bit mask).
inline uint32_t NdBloomSampledStages(const NdLiteView& v, const NdCmdLite& r, uint64_t g) {
  if (!NdBloomIsDraw(r) || !g) return 0;
  uint32_t out = 0, k = 0;
  for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++k)
    if (v.Gen(size_t(r.tex_off) + k) == g) out |= 1u << std::countr_zero(m);
  return out;
}
// c851's opacity: every texel of its viewport is written from its inputs only (no blend / alpha test / alpha to
// coverage / clip planes, write mask 0xF on slot 0).
inline bool NdBloomOpaque(const NdCmdLite& r) {
  return (r.bits & kNdLiteHasPs) && !(r.bits & (kNdLiteBlend | kNdLiteAlphaTest | kNdLiteA2c | kNdLiteClip)) &&
         (r.w & 0xFu) == 0xFu;
}

// Why step 5 refused - the first record after X2 that touches S850, by kind of match. nofact: the record has no
// kNdLiteHasPs / kNdLiteBytesOk (it touches everything);
// addrword: matched on S850's non-zero address word only (another handle: the same guest address = the same EDRAM
// placement, deliberately an alias); realkey: matched on S850's handle (a real S850 reader / writer after X2).
// INFORMATION ONLY here: every sub-reason stays a refusal in NdBloomFindRoles (C2's relaxation needs a reader proof,
// section 8c C2); N3.C2-A relaxes `addrword` behind gta4_quest_n3_c2_addrword in NdBloomFindRolesC2.
inline constexpr uint8_t kNdBloomS850None = 0, kNdBloomS850NoFact = 1, kNdBloomS850AddrWord = 2,
                         kNdBloomS850RealKey = 3;
inline constexpr const char* kNdBloomS850Names[4] = {"-", "nofact", "addrword", "realkey"};
// The sub-reason of record r touching s (NdBloomTouches(v, r, s) true), and the matching key packed as
// handle << 32 | address in *key (0 for nofact).
inline uint8_t NdBloomS850Sub(const NdLiteView& v, const NdCmdLite& r, const NdLiteKey& s, uint64_t* key) {
  if (key) *key = 0;
  uint32_t nkeys = 0;
  switch (NdGmKind(r.kind)) {
    case NdGmKind::kDraw:
    case NdGmKind::kClear:
      if (!(r.bits & kNdLiteHasPs)) return kNdBloomS850NoFact;
      nkeys = 5;
      break;
    case NdGmKind::kResolve:
      if (!(r.bits & kNdLiteBytesOk)) return kNdBloomS850NoFact;
      nkeys = 3;
      break;
    case NdGmKind::kHandoff:
      if (!(r.bits & kNdLiteBytesOk)) return kNdBloomS850NoFact;
      nkeys = 1;
      break;
    default:
      return kNdBloomS850None;
  }
  uint8_t sub = kNdBloomS850None;
  for (uint32_t k = 0; k < nkeys; ++k) {
    if (!r.key[k]) continue;
    const NdLiteKey q = v.Key(r.key[k]);
    if (!NdBloomSame(q, s)) continue;
    const uint8_t this_sub = q.handle == s.handle ? kNdBloomS850RealKey : kNdBloomS850AddrWord;
    if (this_sub > sub) {
      sub = this_sub;
      if (key) *key = uint64_t(q.handle) << 32 | q.address;
    }
  }
  return sub;
}

// ---- roles ------------------------------------------------------------------------------------------------------
struct NdBloomRoles {
  uint32_t why = kNdBloomRejNoComp;
  size_t comp = SIZE_MAX, b1 = SIZE_MAX, x1 = SIZE_MAX, b2 = SIZE_MAX, x2 = SIZE_MAX;
  size_t d851 = SIZE_MAX, x852 = SIZE_MAX;
  uint64_t comp_ps = 0, b1_ps = 0, b2_ps = 0, t869 = 0, t852 = 0;
  uint64_t uncovered_ps = 0;  // the last uncovered bloom composite seen (log)
  NdLiteKey s850{}, s851{};
  bool t852_only = false;     // T852's only reader is B1 (information: X852 would be bloom-only too)
  uint32_t alias_after = 0;   // commands after X2 attaching a surface with S850's non-zero EDRAM base (information)
  size_t visited = 0;
  // Step 5's offender (why == kNdBloomRejS850): its index, NdBloomS850Sub, the matching key, its kind (NdGmKind)
  // and PS / destination (r.a)
  size_t s850_at = SIZE_MAX;
  uint8_t s850_sub = kNdBloomS850None, s850_kind = 0;
  uint64_t s850_key = 0, s850_a = 0;
  bool ok() const { return why == kNdBloomRejOk; }
  // N3 narrow ceiling 4096 (quest/nfg/nfg_ceiling.inc): the blur roles B1 / X1 / B2 / X2 are known once step 4 passed,
  // whatever a later step (4b alias, 5 s850, 6 readers, 7-8 T852 / X852 / D851, the PS gate) refused. A ceiling may
  // produce a wrong picture, so it arms on these roles and is not gated on the exactness steps.
  bool blur_roles_known() const {
    return b1 != SIZE_MAX && x1 != SIZE_MAX && b2 != SIZE_MAX && x2 != SIZE_MAX;
  }
};

// Finds the chain by resource roles over the frame's records. ps_any: the blur hash gate off.
inline NdBloomRoles NdBloomFindRoles(const NdLiteView& v, bool ps_any = false) {
  NdBloomRoles o;
  const size_t n = v.size();
  // 1. the composite: the last covered draw; uncovered bloom composites anywhere are remembered
  for (size_t i = n; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    ++o.visited;
    if (!NdBloomIsDraw(r) || !(r.bits & kNdLiteHasPs)) continue;
    if (o.comp == SIZE_MAX && NdBloomCovered(r.a)) o.comp = i;
    if (NdBloomUncovered(r.a) && !o.uncovered_ps) o.uncovered_ps = r.a;
  }
  if (o.uncovered_ps) { o.why = kNdBloomRejUncovered; return o; }
  if (o.comp == SIZE_MAX) { o.why = kNdBloomRejNoComp; return o; }
  const NdCmdLite& rc = v.Rec(o.comp);
  o.comp_ps = rc.a;
  o.t869 = NdBloomStageGen(v, rc, kNdBloomStage);
  if (!o.t869) { o.why = kNdBloomRejCompTex; return o; }
  // 2. the writers of T869 (resolves) and its non-draw readers (handoffs) over the whole frame
  size_t w[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
  uint32_t nw = 0;
  for (size_t i = 0; i < n; ++i) {
    const NdCmdLite& r = v.Rec(i);
    const NdGmKind k = NdGmKind(r.kind);
    if (k == NdGmKind::kResolve && r.a == o.t869) { if (nw < 3) w[nw] = i; ++nw; }
    if (k == NdGmKind::kHandoff && r.a == o.t869) { o.why = kNdBloomRejReaders; return o; }
  }
  o.visited += n;
  if (nw != 2 || w[1] >= o.comp) { o.why = kNdBloomRejWriters; return o; }
  o.x1 = w[0];
  o.x2 = w[1];
  const NdCmdLite& r1 = v.Rec(o.x1);
  const NdCmdLite& r2 = v.Rec(o.x2);
  const auto clean = [](const NdCmdLite& r) {
    return (r.bits & kNdLiteBytesOk) && (r.bits & kNdLiteExp0) && r.key[0] &&
           !(r.w & (kNdR3ResolveClearColor | kNdR3ResolveClearDepth)) && (r.b0 & 7u) != 4u;
  };
  if (!clean(r1) || !clean(r2)) { o.why = kNdBloomRejSrc; return o; }
  o.s850 = v.Key(r1.key[0]);
  if (!NdBloomSame(v.Key(r2.key[0]), o.s850)) { o.why = kNdBloomRejSrc; return o; }
  // 3. B2: the only S850 command between X1 and X2, a draw writing S850 and sampling T869
  for (size_t i = o.x1 + 1; i < o.x2; ++i) {
    const NdCmdLite& r = v.Rec(i);
    if (!NdBloomTouches(v, r, o.s850)) continue;
    if (o.b2 != SIZE_MAX || !NdBloomWrites(v, r, o.s850) || !NdBloomSampledStages(v, r, o.t869)) {
      o.why = kNdBloomRejB2;
      return o;
    }
    o.b2 = i;
  }
  if (o.b2 == SIZE_MAX) { o.why = kNdBloomRejB2; return o; }
  // 4. B1: the last S850 command before X1 - a draw writing S850 that does not sample T869
  for (size_t i = o.x1; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    if (!NdBloomTouches(v, r, o.s850)) continue;
    if (!NdBloomWrites(v, r, o.s850) || NdBloomSampledStages(v, r, o.t869)) { o.why = kNdBloomRejB1; return o; }
    o.b1 = i;
    break;
  }
  if (o.b1 == SIZE_MAX) { o.why = kNdBloomRejB1; return o; }
  o.b1_ps = v.Rec(o.b1).a;
  o.b2_ps = v.Rec(o.b2).a;
  // 4b. no other placement owner of S850's EDRAM base between B1 and X2 (an attachment aliasing the base that is not
  //     S850 itself: the reference B2's scope begin would materialize S850 from it, mode 2 keeps B1's content)
  if (o.s850.base)
    for (size_t i = o.b1 + 1; i < o.x2; ++i) {
      const NdCmdLite& r = v.Rec(i);
      if (!(NdBloomIsDraw(r) || NdGmKind(r.kind) == NdGmKind::kClear) || !(r.bits & kNdLiteHasPs)) continue;
      for (uint32_t k = 0; k < 5; ++k) {
        if (!r.key[k]) continue;
        const NdLiteKey q = v.Key(r.key[k]);
        if (q.base == o.s850.base && !NdBloomSame(q, o.s850)) { o.why = kNdBloomRejAlias; return o; }
      }
    }
  // 5. nothing else touches S850 after X2 (B1..X2 are checked above)
  for (size_t i = o.x2 + 1; i < n; ++i) {
    const NdCmdLite& r = v.Rec(i);
    if (NdBloomTouches(v, r, o.s850)) {
      o.why = kNdBloomRejS850;
      o.s850_at = i;  // (N3 C0: the offender, information only - still a refusal)
      o.s850_sub = NdBloomS850Sub(v, r, o.s850, &o.s850_key);
      o.s850_kind = r.kind;
      o.s850_a = r.a;
      return o;
    }
    if (o.s850.base && (NdBloomIsDraw(r) || NdGmKind(r.kind) == NdGmKind::kClear) && (r.bits & kNdLiteHasPs))
      for (uint32_t k = 1; k < 5; ++k)
        if (r.key[k] && v.Key(r.key[k]).base == o.s850.base) { ++o.alias_after; break; }
  }
  // 6. T869's draw readers: exactly B2 and the composite, the composite only at stage 3
  for (size_t i = 0; i < n; ++i) {
    const NdCmdLite& r = v.Rec(i);
    const uint32_t st = NdBloomSampledStages(v, r, o.t869);
    if (!st) continue;
    if (i == o.b2) continue;
    if (i == o.comp && st == (1u << kNdBloomStage)) continue;
    o.why = kNdBloomRejReaders;
    return o;
  }
  // 7. T852 (B1's only texture), its writer X852 (S851) and c851 (the last S851 writer before X852, opaque, the
  //    first S851 command of the frame)
  const NdCmdLite& rb1 = v.Rec(o.b1);
  if (std::popcount(rb1.tex_mask) != 1) { o.why = kNdBloomRejT852; return o; }
  o.t852 = v.Gen(rb1.tex_off);
  for (size_t i = o.b1; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    if (NdGmKind(r.kind) == NdGmKind::kResolve && r.a == o.t852) { o.x852 = i; break; }
  }
  if (o.x852 == SIZE_MAX || !clean(v.Rec(o.x852))) { o.why = kNdBloomRejX852; return o; }
  o.s851 = v.Key(v.Rec(o.x852).key[0]);
  for (size_t i = o.x852; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    if (NdBloomWrites(v, r, o.s851)) { o.d851 = i; break; }
  }
  if (o.d851 == SIZE_MAX || !NdBloomOpaque(v.Rec(o.d851))) { o.why = kNdBloomRejD851; return o; }
  for (size_t i = 0; i < o.d851; ++i)
    if (NdBloomTouches(v, v.Rec(i), o.s851)) { o.why = kNdBloomRejD851First; return o; }
  // (T852 readers: information only)
  o.t852_only = true;
  for (size_t i = 0; i < n && o.t852_only; ++i) {
    const NdCmdLite& r = v.Rec(i);
    if (i != o.b1 && NdBloomSampledStages(v, r, o.t852)) o.t852_only = false;
    if (NdGmKind(r.kind) == NdGmKind::kHandoff && r.a == o.t852) o.t852_only = false;
  }
  o.visited += 3 * n;
  // 8. the blur hash gate
  if (!ps_any && (!NdBloomBlurPs(o.b1_ps) || !NdBloomBlurPs(o.b2_ps))) { o.why = kNdBloomRejPs; return o; }
  o.why = kNdBloomRejOk;
  return o;
}

// The commands mode 2 does not record (in command order): B1 (its scope begin's materialization kept as a host step),
// X1, B2, X2.
inline std::array<size_t, 4> NdBloomSkipSet(const NdBloomRoles& r) { return {r.b1, r.x1, r.b2, r.x2}; }

// ---- the addrword relax switch ------------------
// gta4_quest_n3_c2_addrword 1 with C2 latched (gta4_quest_n3 bit 64): a step-5 touch of S850 after X2 whose sub-reason is
// `addrword` (S850's non-zero guest address word, another handle: the C0 device offender, address word 0x00030001,
// handle 0x40076EB0, on 157 / 157 plans) is NOT a refusal; `realkey` (S850's own handle) and `nofact` (a record without
// its facts) still refuse. THIS IS NOT THE READER PROOF of section 8c C2: it lets the lock A/B measure C2's gain first
// (win first, then the check); the exactness check (the bloom-off oracle + a control that must FAIL) follows only if
// the gain passes. NdBloomFindRoles itself is unchanged (byte-identical: its PGO profile and the default path's role
// search); NdBloomFindRolesC2 runs it and, on an addrword refusal with the switch on, resumes step 5 after the offender
// and finishes steps 6-8 (NdBloomRolesFrom6, the same steps as NdBloomFindRoles' tail).
inline bool NdBloomRelaxes(uint8_t sub, bool relax_addrword) {
  return relax_addrword && sub == kNdBloomS850AddrWord;
}
// The relaxed records of a frame (count, the first one: index, kind, the matching key handle << 32 | address, a; the
// indices of the first kNdBloomRelaxKeep, for the offender dump - every relaxed record of a dumped frame, not only
// the first).
inline constexpr uint32_t kNdBloomRelaxKeep = 8;
struct NdBloomRelax {
  uint32_t n = 0;
  size_t first = SIZE_MAX;
  uint8_t kind = 0;
  uint64_t key = 0, a = 0;
  std::array<size_t, kNdBloomRelaxKeep> at{};
};
// Steps 6 (T869's readers), 7 (T852 / X852 / c851) and 8 (the blur hash gate) of NdBloomFindRoles on roles that passed
// steps 1-5: the same code as NdBloomFindRoles' tail (host test: TestC2Relax compares both on frames where they meet).
inline void NdBloomRolesFrom6(const NdLiteView& v, NdBloomRoles& o, bool ps_any) {
  const size_t n = v.size();
  const auto clean = [](const NdCmdLite& r) {
    return (r.bits & kNdLiteBytesOk) && (r.bits & kNdLiteExp0) && r.key[0] &&
           !(r.w & (kNdR3ResolveClearColor | kNdR3ResolveClearDepth)) && (r.b0 & 7u) != 4u;
  };
  // 6. T869's draw readers: exactly B2 and the composite, the composite only at stage 3
  for (size_t i = 0; i < n; ++i) {
    const NdCmdLite& r = v.Rec(i);
    const uint32_t st = NdBloomSampledStages(v, r, o.t869);
    if (!st) continue;
    if (i == o.b2) continue;
    if (i == o.comp && st == (1u << kNdBloomStage)) continue;
    o.why = kNdBloomRejReaders;
    return;
  }
  // 7. T852, X852, c851
  const NdCmdLite& rb1 = v.Rec(o.b1);
  if (std::popcount(rb1.tex_mask) != 1) { o.why = kNdBloomRejT852; return; }
  o.t852 = v.Gen(rb1.tex_off);
  for (size_t i = o.b1; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    if (NdGmKind(r.kind) == NdGmKind::kResolve && r.a == o.t852) { o.x852 = i; break; }
  }
  if (o.x852 == SIZE_MAX || !clean(v.Rec(o.x852))) { o.why = kNdBloomRejX852; return; }
  o.s851 = v.Key(v.Rec(o.x852).key[0]);
  for (size_t i = o.x852; i-- > 0;) {
    const NdCmdLite& r = v.Rec(i);
    if (NdBloomWrites(v, r, o.s851)) { o.d851 = i; break; }
  }
  if (o.d851 == SIZE_MAX || !NdBloomOpaque(v.Rec(o.d851))) { o.why = kNdBloomRejD851; return; }
  for (size_t i = 0; i < o.d851; ++i)
    if (NdBloomTouches(v, v.Rec(i), o.s851)) { o.why = kNdBloomRejD851First; return; }
  o.t852_only = true;
  for (size_t i = 0; i < n && o.t852_only; ++i) {
    const NdCmdLite& r = v.Rec(i);
    if (i != o.b1 && NdBloomSampledStages(v, r, o.t852)) o.t852_only = false;
    if (NdGmKind(r.kind) == NdGmKind::kHandoff && r.a == o.t852) o.t852_only = false;
  }
  o.visited += 3 * n;
  // 8. the blur hash gate
  if (!ps_any && (!NdBloomBlurPs(o.b1_ps) || !NdBloomBlurPs(o.b2_ps))) { o.why = kNdBloomRejPs; return; }
  o.why = kNdBloomRejOk;
}
// NdBloomFindRoles with the C2-A switch. relax_addrword false: exactly NdBloomFindRoles (rx->n = 0). True: every addrword
// touch after X2 is relaxed (counted in *rx, not a refusal; the alias_after rule applied to it as to any non-touching
// record); the first realkey / nofact touch after X2 still refuses (s850_at / _sub / _key / _kind / _a name it). A frame
// whose step 5 passed only by relaxing reports s850_at = SIZE_MAX (the relaxed record is rx->first).
inline NdBloomRoles NdBloomFindRolesC2(const NdLiteView& v, bool ps_any, bool relax_addrword, NdBloomRelax* rx) {
  NdBloomRoles o = NdBloomFindRoles(v, ps_any);
  if (rx) *rx = NdBloomRelax{};
  if (!NdBloomRelaxes(o.s850_sub, relax_addrword) || o.why != kNdBloomRejS850 || o.s850_at >= v.size()) return o;
  NdBloomRelax r;
  const size_t n = v.size();
  size_t at = o.s850_at;
  for (;;) {  // `at` touches S850 by its address word only: relaxed
    const NdCmdLite& ra = v.Rec(at);
    if (!r.n) {
      r.first = at;
      r.kind = ra.kind;
      r.key = o.s850_key;
      r.a = ra.a;
    }
    if (r.n < kNdBloomRelaxKeep) r.at[r.n] = at;
    ++r.n;
    if (o.s850.base && (NdBloomIsDraw(ra) || NdGmKind(ra.kind) == NdGmKind::kClear) && (ra.bits & kNdLiteHasPs))
      for (uint32_t k = 1; k < 5; ++k)
        if (ra.key[k] && v.Key(ra.key[k]).base == o.s850.base) { ++o.alias_after; break; }
    size_t next = SIZE_MAX;
    for (size_t i = at + 1; i < n; ++i) {  // step 5 resumed (the same rule as NdBloomFindRoles)
      const NdCmdLite& q = v.Rec(i);
      if (NdBloomTouches(v, q, o.s850)) { next = i; break; }
      if (o.s850.base && (NdBloomIsDraw(q) || NdGmKind(q.kind) == NdGmKind::kClear) && (q.bits & kNdLiteHasPs))
        for (uint32_t k = 1; k < 5; ++k)
          if (q.key[k] && v.Key(q.key[k]).base == o.s850.base) { ++o.alias_after; break; }
    }
    if (rx) *rx = r;
    if (next == SIZE_MAX) break;
    const NdCmdLite& q = v.Rec(next);
    uint64_t key = 0;
    const uint8_t sub = NdBloomS850Sub(v, q, o.s850, &key);
    if (!NdBloomRelaxes(sub, true)) {  // realkey / nofact: still a refusal
      o.s850_at = next;
      o.s850_sub = sub;
      o.s850_key = key;
      o.s850_kind = q.kind;
      o.s850_a = q.a;
      return o;
    }
    o.s850_key = key;
    at = next;
  }
  o.s850_at = SIZE_MAX;
  o.s850_sub = kNdBloomS850None;
  o.s850_key = o.s850_a = 0;
  o.s850_kind = 0;
  o.visited += n;
  NdBloomRolesFrom6(v, o, ps_any);
  return o;
}

// ---- the s850 offender dump ('bloom-off s850-offender', a budget per class: NdBloomDumpTake) ------------
// Everything the reader proof of section 8c C2 needs from the device about one step-5 record: its index, kind / raw
// type, a (draw / clear: the PS hash; resolve: the destination generation; handoff: the source generation), vs, the
// flag bits (hex + names), w / b0 / used / prim, the sampled generations, every key slot (handle / address / base /
// WxH) with its match against S850 (realkey: same handle; addrword: same non-zero address word, another handle; base:
// the same EDRAM base only), S850's own key, and the matching key split into handle / address word. verdict:
// "refused" or "relaxed". Standalone (snprintf): host-tested.
inline const char* NdBloomKindName(uint8_t kind) {
  switch (NdGmKind(kind)) {
    case NdGmKind::kDraw: return "draw";
    case NdGmKind::kClear: return "clear";
    case NdGmKind::kResolve: return "resolve";
    case NdGmKind::kHandoff: return "handoff";
    case NdGmKind::kMarker: return "marker";
    default: return "other";
  }
}
inline std::string NdBloomBitsText(uint16_t bits) {
  static constexpr const char* kNames[16] = {"has_ps",    "usage",    "bytes_ok",   "blend",       "dst_alpha",
                                             "alpha_test", "a2c",      "clip",       "ds_effect",   "ds_write",
                                             "depth_test", "depth_write", "stencil", "exp0",        "rebuild",
                                             "ps41vs20"};
  std::string s;
  for (uint32_t b = 0; b < 16; ++b)
    if (bits >> b & 1u) {
      if (!s.empty()) s += '|';
      s += kNames[b];
    }
  return s.empty() ? std::string("-") : s;
}
// How key q matches S850: "realkey" (same handle), "addrword" (same non-zero address word, another handle), "base"
// (only the same non-zero EDRAM base), "-" (none).
inline const char* NdBloomKeyMatch(const NdLiteKey& q, const NdLiteKey& s850) {
  if (!q.handle || !s850.handle) return "-";
  if (q.handle == s850.handle) return "realkey";
  if (q.address && q.address == s850.address) return "addrword";
  if (q.base && q.base == s850.base) return "base";
  return "-";
}
inline std::string NdBloomOffenderText(const NdLiteView& v, size_t idx, const NdLiteKey& s850, const char* verdict) {
  char buf[320];
  if (idx >= v.size()) {
    std::snprintf(buf, sizeof(buf), "at=%zu n=%zu verdict=%s (out of range)", idx, v.size(), verdict);
    return buf;
  }
  const NdCmdLite& r = v.Rec(idx);
  uint64_t key = 0;
  const uint8_t sub = NdBloomS850Sub(v, r, s850, &key);
  std::string out;
  std::snprintf(buf, sizeof(buf),
                "at=%zu n=%zu verdict=%s sub=%s kind=%s(%u) type=%u a=%016llX vs=%016llX bits=0x%04X[%s] w=0x%X b0=0x%X "
                "used=0x%02X prim=%u/%u",
                idx, v.size(), verdict, kNdBloomS850Names[sub & 3u], NdBloomKindName(r.kind), unsigned(r.kind),
                unsigned(r.type), static_cast<unsigned long long>(r.a), static_cast<unsigned long long>(r.vs),
                unsigned(r.bits), NdBloomBitsText(r.bits).c_str(), unsigned(r.w), unsigned(r.b0), unsigned(r.used),
                unsigned(r.prim_type), unsigned(r.prim_count));
  out += buf;
  out += " tex[";
  uint32_t k = 0;
  for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++k) {
    std::snprintf(buf, sizeof(buf), "%s%u:%llu", k ? "," : "", unsigned(std::countr_zero(m)),
                  static_cast<unsigned long long>(v.Gen(size_t(r.tex_off) + k)));
    out += buf;
  }
  out += "] keys[";
  bool any = false;
  for (uint32_t s = 0; s < 5; ++s) {
    if (!r.key[s]) continue;
    const NdLiteKey q = v.Key(r.key[s]);
    if (q == NdLiteKey{}) continue;  // (a built empty slot: nothing attached there)
    std::snprintf(buf, sizeof(buf), "%sk%u=%08X/%08X/%X/%ux%u:%s", any ? "," : "", s, unsigned(q.handle),
                  unsigned(q.address), unsigned(q.base), unsigned(q.width), unsigned(q.height), NdBloomKeyMatch(q, s850));
    out += buf;
    any = true;
  }
  std::snprintf(buf, sizeof(buf),
                "] s850=%08X/%08X/%X/%ux%u match_key=%016llX handle/addrword=%08X/%08X same_handle=%d same_addrword=%d",
                unsigned(s850.handle), unsigned(s850.address), unsigned(s850.base), unsigned(s850.width),
                unsigned(s850.height), static_cast<unsigned long long>(key), unsigned(key >> 32),
                unsigned(key & 0xFFFFFFFFull), (key && uint32_t(key >> 32) == s850.handle) ? 1 : 0,
                (key && s850.address && uint32_t(key & 0xFFFFFFFFull) == s850.address) ? 1 : 0);
  out += buf;
  return out;
}
// The dump's budget (one shared budget of 4 per process was spent by the default mode-1 plans of the first gameplay
// seconds, before an A/B's live cvars switch C2 / the relax on, so no run could log a relaxed record). Three classes
// with their own budget: kNdBloomDumpRefused (step 5 refused, the switch off: every mode >= 1), kNdBloomDumpRelaxed (a
// frame whose step 5 relaxed >= 1 addrword record: one line per relaxed record of the frame, up to kNdBloomRelaxKeep;
// the budget counts frames), kNdBloomDumpRefusedOn (step 5 refused with the switch on: a realkey / nofact record, after
// relaxed ones or not). Each class: its first kNdBloomOffenderDumps; after that, a NEW offender signature (class, sub,
// kind, the matching key) still gets its line, kNdBloomOffenderSigs signatures in all (another offender than the
// loading / spawn one is never lost to the budget).
enum : uint8_t { kNdBloomDumpRefused = 0, kNdBloomDumpRelaxed, kNdBloomDumpRefusedOn, kNdBloomDumpClasses };
inline constexpr const char* kNdBloomDumpNames[kNdBloomDumpClasses] = {"refused", "relaxed", "refused_relax_on"};
inline constexpr uint32_t kNdBloomOffenderDumps = 4;   // per class (per BloomOffState: per process in practice)
inline constexpr uint32_t kNdBloomOffenderSigs = 16;  // distinct signatures remembered (all classes)
struct NdBloomDumpBudget {
  std::array<uint32_t, kNdBloomDumpClasses> n{};  // lines (relaxed: frames) taken per class
  uint32_t sigs = 0;
  std::array<uint64_t, kNdBloomOffenderSigs> sig{};
  uint32_t lines = 0;  // the line counter (#k of the dump lines)
};
inline uint64_t NdBloomOffenderSig(uint8_t cls, uint8_t sub, uint8_t kind, uint64_t key) {
  return (key * 0x9E3779B97F4A7C15ull) ^ (uint64_t(cls) << 16 | uint64_t(sub) << 8 | kind);
}
// Take a dump line (relaxed: a frame) of class cls for an offender with signature sig: the class's first
// kNdBloomOffenderDumps, then only a signature not seen before (while kNdBloomOffenderSigs are free).
inline bool NdBloomDumpTake(NdBloomDumpBudget& b, uint8_t cls, uint64_t sig) {
  if (cls >= kNdBloomDumpClasses) return false;
  bool seen = false;
  for (uint32_t i = 0; i < b.sigs && !seen; ++i) seen = b.sig[i] == sig;
  const bool fresh = !seen && b.sigs < kNdBloomOffenderSigs;
  if (b.n[cls] >= kNdBloomOffenderDumps && !fresh) return false;
  if (fresh) b.sig[b.sigs++] = sig;
  ++b.n[cls];
  return true;
}
// The offender lines of one plan (BloomOffFindRoles prints them): a relaxed frame -> one line per relaxed record (up to
// kNdBloomRelaxKeep; rec = 1..n of rx.n), then step 5's refusal, if any (rec 0) - each behind its class's budget.
struct NdBloomDumpLine {
  size_t at = SIZE_MAX;
  uint8_t cls = 0;
  uint32_t rec = 0, recs = 0;
};
using NdBloomDumpLines = std::array<NdBloomDumpLine, kNdBloomRelaxKeep + 1>;
inline uint32_t NdBloomDumpPlan(NdBloomDumpBudget& b, const NdLiteView& v, const NdBloomRoles& r,
                                const NdBloomRelax& rx, bool relax, NdBloomDumpLines& out) {
  uint32_t n = 0;
  if (rx.n && rx.first < v.size()) {
    uint64_t key = 0;
    const uint8_t sub = NdBloomS850Sub(v, v.Rec(rx.first), r.s850, &key);
    if (NdBloomDumpTake(b, kNdBloomDumpRelaxed, NdBloomOffenderSig(kNdBloomDumpRelaxed, sub, rx.kind, key))) {
      const uint32_t kept = std::min(rx.n, kNdBloomRelaxKeep);
      for (uint32_t i = 0; i < kept; ++i) out[n++] = NdBloomDumpLine{rx.at[i], kNdBloomDumpRelaxed, i + 1, rx.n};
    }
  }
  if (r.why == kNdBloomRejS850 && r.s850_at < v.size()) {
    const uint8_t cls = relax ? kNdBloomDumpRefusedOn : kNdBloomDumpRefused;
    if (NdBloomDumpTake(b, cls, NdBloomOffenderSig(cls, r.s850_sub, r.s850_kind, r.s850_key)))
      out[n++] = NdBloomDumpLine{r.s850_at, cls, 0, 0};
  }
  return n;
}

// ---- the report window's counters, cumulative for N3 ------------------------------------------------------
// The bloom-off counters are per 5 s report window (the bloom-off line); N3 (quest/nfg/n3_cvars.inc N3WindowReset /
// N3Log) snapshots them at its own window boundaries as CUMULATIVE values and prints deltas. Before it read the window
// counters themselves, so c2[skip, frames, win_moved, stale869] and the c2: oracle tally came out as 0 / 1 / 2^64 - k
// on the device (8c "Found in the probe" 1). The window now rolls into `closed` instead of being dropped and N3 reads
// closed[k] + win[k], which never goes down. NdBloomRoll is out of line and noexcept (a plain call where the report did
// `c = {}`: the report's control flow, and so its PGO profile, unchanged).
#if defined(_MSC_VER) && !defined(__clang__)
#define ND_BLOOM_NOINLINE __declspec(noinline)
#else
#define ND_BLOOM_NOINLINE __attribute__((noinline))
#endif
template <size_t N>
ND_BLOOM_NOINLINE void NdBloomRoll(std::array<uint64_t, N>& win, std::array<uint64_t, N>& closed) noexcept {
  for (size_t k = 0; k < N; ++k) {
    closed[k] += win[k];
    win[k] = 0;
  }
}
#undef ND_BLOOM_NOINLINE
template <size_t N>
inline uint64_t NdBloomCumAt(const std::array<uint64_t, N>& win, const std::array<uint64_t, N>& closed, size_t k) {
  return closed[k] + win[k];
}

// ---- the classifier (negative control of the role search) ----------------------------------------------------------
// Is draw `idx` bloom-only by its consumers in the frame: every later consumer of its colour target 0 (until the next
// command touching that surface, which is itself a consumer: it may load the content) is a resolve whose texture is
// read only by bloom-only draws or by the composite at stage 3 (T869), or a bloom-only draw. EDRAM aliasing (same
// non-zero base: the luminance chain materializes 851 -> 853 -> 850 through it) makes a later draw on an aliasing
// surface a consumer too. Content reaching the frame end unconsumed is accepted only on `carry_key` (S850: the next
// frame's materialization, which the window certificate covers; `carry` is set) - any other surface may be read after
// the frame (present, the next frame). c853 (-> 854 -> pyramid -> 868 at stage 4), c866 (-> 868) and c851 (-> 853 by
// the EDRAM alias) are refused; B1 / B2 accepted.
inline bool NdBloomOnly(const NdLiteView& v, size_t idx, size_t comp, uint64_t t_bloom, const NdLiteKey* carry_key,
                        uint32_t depth = 0, bool* carry = nullptr) {
  if (depth > 8 || idx >= v.size() || comp >= v.size()) return false;
  const NdCmdLite& r = v.Rec(idx);
  if (!NdBloomIsDraw(r) || !(r.bits & kNdLiteHasPs) || !r.key[1]) return false;
  const NdLiteKey s = v.Key(r.key[1]);
  const auto aliases = [&](const NdCmdLite& q) {
    if (!s.base || !(NdBloomIsDraw(q) || NdGmKind(q.kind) == NdGmKind::kClear) || !(q.bits & kNdLiteHasPs)) return false;
    for (uint32_t k = 1; k < 5; ++k)
      if (q.key[k] && v.Key(q.key[k]).base == s.base) return true;
    return false;
  };
  for (size_t i = idx + 1; i < v.size(); ++i) {
    const NdCmdLite& q = v.Rec(i);
    const NdGmKind k = NdGmKind(q.kind);
    if (k == NdGmKind::kResolve && (q.bits & kNdLiteBytesOk) && q.key[0] && NdBloomSame(v.Key(q.key[0]), s)) {
      const uint64_t g = q.a;
      for (size_t j = i + 1; j < v.size(); ++j) {
        const NdCmdLite& u = v.Rec(j);
        if (NdGmKind(u.kind) == NdGmKind::kResolve && u.a == g) break;  // rewritten: later readers read new content
        if (NdGmKind(u.kind) == NdGmKind::kHandoff && u.a == g) return false;
        const uint32_t st = NdBloomSampledStages(v, u, g);
        if (!st) continue;
        if (j == comp) {
          if (g != t_bloom || st != (1u << kNdBloomStage)) return false;
          continue;
        }
        if (!NdBloomOnly(v, j, comp, t_bloom, carry_key, depth + 1, carry)) return false;
      }
      continue;
    }
    if (NdBloomTouches(v, q, s) || aliases(q)) {
      if (k != NdGmKind::kDraw) return false;            // a clear / handoff / unknown resolve on it
      return NdBloomOnly(v, i, comp, t_bloom, carry_key, depth + 1, carry);  // the next writer loads the content
    }
  }
  if (!carry_key || !NdBloomSame(s, *carry_key)) return false;
  if (carry) *carry = true;
  return true;
}

// ---- per-frame decision ----------------------------------------------------------------------------------------------
struct NdBloomFrameIn {
  uint32_t mode = 0;
  bool roles_ok = false;
  bool e9 = false;        // gta4_quest_nd_post2 != 0
  bool covered = false;   // the composite's key bit applies (filter < 2, no temporal composite)
  uint32_t win_bits = 0;  // NdEyeWindowFrame bits (0: no recorded stereo frame)
  uint32_t run = 0;       // skipped frames in a row before this one
  bool oracle = false;    // this frame is the oracle's reference frame
};
inline uint32_t NdBloomDecide(const NdBloomFrameIn& in) {
  if (in.mode < kNdBloomSkip) return kNdBloomRefMode;
  if (!in.roles_ok) return kNdBloomRefRoles;
  if (in.e9) return kNdBloomRefE9;
  if (!in.covered) return kNdBloomRefCover;
  if (!(in.win_bits & kNdBloomWinOn)) return kNdBloomRefWhole;
  if (in.run >= kNdBloomMaxRun) return kNdBloomRefRun;
  if (in.oracle) return kNdBloomRefOracle;
  return kNdBloomRefSkip;
}
// The frame after a skipped one: its windows moved (a texel of the old window outside the new one keeps the unblurred
// content in S851 - counted, not prevented).
inline bool NdBloomWinMoved(bool prev_skipped, uint32_t win_bits) {
  return prev_skipped && (win_bits & kNdBloomWinOn) && (win_bits & kNdBloomWinChanged);
}
// The oracle picks every n-th eligible frame (counter counts eligible frames).
inline bool NdBloomOraclePick(uint64_t counter, uint32_t n) { return n && counter % n == 0; }
// The host's mode for the cvar value (gta4_quest_bloom_off 3): the title removes the blur passes itself, the host
// keeps mode 1's key bit (B = 0 whatever T869 holds) and never plans a mode-2 skip (no blur commands to find; N3 C2
// refuses under 3: n3_cvars.inc). 0 / 1 / 2: n3_mode, what N3BloomMode gave for the cvar (unchanged).
inline uint32_t NdBloomHostMode(uint32_t cvar, uint32_t n3_mode) {
  return cvar == kNdBloomGuest ? kNdBloomZero : n3_mode;
}
// Mode 1 needs no plan (the key bit is decided per draw in BuildSharedConstantKey): the role search runs only every
// kNdBloomPlanEvery1-th frame there, for the statistics and the plan line (the recorder CPU). Mode 2 plans every
// frame. tick counts the plan calls.
inline bool NdBloomPlanNeeded(uint32_t mode, uint64_t tick) {
  return mode >= kNdBloomSkip || (mode == kNdBloomZero && tick % kNdBloomPlanEvery1 == 0);
}
// The frame after a skipped one: reads of the skipped frame's T869 (texture t_prev) before this frame's first
// resolve into it - draws sampling it at any stage, handoffs from it. Such a reader (a frame whose roles are
// refused: an uncovered composite, a cutscene / phone path) would see T869 of the last reference frame (1..31 frames
// old). Counted and logged (stale869), not prevented (the skip is already recorded). first: the first one's index.
inline uint32_t NdBloomStaleReads(const NdLiteView& v, uint64_t t_prev, size_t* first = nullptr) {
  if (first) *first = SIZE_MAX;
  if (!t_prev) return 0;
  uint32_t n = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    const NdCmdLite& r = v.Rec(i);
    const NdGmKind k = NdGmKind(r.kind);
    if (k == NdGmKind::kResolve && r.a == t_prev) break;  // rewritten: later readers read this frame's content
    const bool reads = (k == NdGmKind::kHandoff && r.a == t_prev) || NdBloomSampledStages(v, r, t_prev) != 0;
    if (!reads) continue;
    if (first && !n) *first = i;
    ++n;
  }
  return n;
}

// ---- the oracle's compare ------------------------------------------------------------------------------------------
struct NdBloomRect {  // [x0, x1) x [y0, y1); empty (x1 <= x0 or y1 <= y0): nothing inside
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Inside(uint32_t x, uint32_t y) const {
    return int32_t(x) >= x0 && int32_t(x) < x1 && int32_t(y) >= y0 && int32_t(y) < y1;
  }
};
inline NdBloomRect NdBloomShrink(NdBloomRect r, int32_t px) {
  r.x0 += px; r.y0 += px; r.x1 -= px; r.y1 -= px;
  return r;
}
// Texels outside `inside` whose `texel` bytes differ between a and b (w x h, tightly packed). first: the first one.
inline uint64_t NdBloomDiffOutside(const uint8_t* a, const uint8_t* b, uint32_t w, uint32_t h, uint32_t texel,
                                   const NdBloomRect& inside, uint64_t* first) {
  uint64_t diff = 0;
  if (first) *first = UINT64_MAX;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      if (inside.Inside(x, y)) continue;
      const uint64_t t = uint64_t(y) * w + x;
      bool same = true;
      for (uint32_t k = 0; k < texel; ++k) same &= a[t * texel + k] == b[t * texel + k];
      if (same) continue;
      if (first && !diff) *first = t;
      ++diff;
    }
  return diff;
}
// Texels outside `inside`: the compared region's size. 0 = a VACUOUS compare (the next frame was a whole-eye frame:
// c851 overwrote everything - true, but it says nothing about the skip).
inline uint64_t NdBloomCountOutside(uint32_t w, uint32_t h, const NdBloomRect& inside) {
  const int64_t x0 = std::max<int64_t>(0, inside.x0), y0 = std::max<int64_t>(0, inside.y0);
  const int64_t x1 = std::min<int64_t>(w, inside.x1), y1 = std::min<int64_t>(h, inside.y1);
  const uint64_t in = x1 > x0 && y1 > y0 ? uint64_t(x1 - x0) * uint64_t(y1 - y0) : 0;
  return uint64_t(w) * h - in;
}
// The masking check: texels INSIDE `inside` where A == R and P != R. Inside W' c851 (opaque) writes every texel, so A
// == R there means the texel kept the materialized reference content: W' (GetScopeTreatment) is wider than c851's
// real write, and a mode-2 difference there (P != R) is hidden by the verdict region. Expected 0 (a byte-exact match
// of c851's output with the blur's output is not a real case).
inline uint64_t NdBloomMasked(const uint8_t* p, const uint8_t* r, const uint8_t* a, uint32_t w, uint32_t h,
                              uint32_t texel, const NdBloomRect& inside) {
  uint64_t n = 0;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      if (!inside.Inside(x, y)) continue;
      const uint64_t t = (uint64_t(y) * w + x) * texel;
      bool ar = true, pr = true;
      for (uint32_t k = 0; k < texel; ++k) {
        ar &= a[t + k] == r[t + k];
        pr &= p[t + k] == r[t + k];
      }
      n += (ar && !pr) ? 1u : 0u;
    }
  return n;
}
// cmp_px: the compared texels (0: VACUOUS - neither EXACT nor a control result).
inline const char* NdBloomVerdict(uint64_t diff, bool neg, uint64_t cmp_px = 1) {
  if (!cmp_px) return "VACUOUS";
  return neg ? (diff ? "CONTROL_OK" : "CONTROL_MISSED") : (diff ? "DIFF" : "EXACT");
}
