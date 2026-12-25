// N1 "the tail": the pure part - the bits of gta4_quest_n1 and their dependency latch, the refusal reasons NdN1Reason
// with their priority and NdN1Decide (S0 and the TAIL / F2 dry run), the HdrTap host twin (F2), the store / dither /
// fp16 model of S0 per luminance band, the HUD blend and TAA clamp models of TAIL, NdN1DiffStats (the O-S0 compare),
// the oracle / control verdicts and the XR-1 copy plan (kind, key, region).
//
// Pure header: std only (host test quest/n1/tests/n1_tests.cpp). Included at global scope (tests) and inside namespace
// rex::graphics::gta4_native (graphics_system.cpp via quest/n1/n1_cvars.inc) and by quest/xr/quest_xr.cpp (the copy
// plan, NdN1DiffStats); every function is inline.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Mutants (negative controls of the host tests): -DM56_MUTANT=<n> (quest/m56/tests/run_m56_tests.sh).
#ifndef M56_MUTANT
#define M56_MUTANT 0
#endif
// Mutants (F2-E / c3 / P2): -DM57_MUTANT=<n> (quest/m57/tests/run_m57_tests.sh).
#ifndef M57_MUTANT
#define M57_MUTANT 0
#endif
// WX0 mutants (gta4_quest_n1_whole; quest/n1/tests/run_n1_wx0_tests.sh): -DN1_WX0_MUTANT=<n>.
#ifndef N1_WX0_MUTANT
#define N1_WX0_MUTANT 0
#endif

namespace quest_n1 {

// ---- bits (gta4_quest_n1) --------------------------------------------------------------------------
inline constexpr uint32_t kN1S0 = 1u;       // T7 writes E (RGBA8 companion per mailbox image); XR-1 = vkCmdCopyImage
inline constexpr uint32_t kN1Tail = 2u;     // T4 / TAA / HUD into E, T7 not recorded (look-class; needs 1)
inline constexpr uint32_t kN1F2 = 4u;       // T4 reads HDR 813 through HdrTap, T1 elided (needs 2)
inline constexpr uint32_t kN1Census = 8u;   // the dry run and counters (no picture change)
inline constexpr uint32_t kN1Oracle = 16u;  // sampled same-frame shadows (O-S0; O-TAIL / O-F2 with their bits)
inline constexpr uint32_t kN1Neg = 32u;     // negative controls on oracle frames only (needs 16)
inline constexpr uint32_t kN1E16 = 64u;     // reserved: plan B E16 (built only if K2 says so)
inline constexpr uint32_t kN1Known = 127u;
// What this build implements. (TAIL: default off, look class.) (F2: default off - the lazy T1 and T4's HdrTap fold on
// 813, O-F2.) E16 (64) is refused "not_built" (it needs K2).
inline constexpr uint32_t kN1Built = kN1S0 | kN1Tail | kN1F2 | kN1Census | kN1Oracle | kN1Neg;
// Bits that change GPU work (the trip guards them; a ceiling refuses them).
inline constexpr uint32_t kN1Gpu = kN1S0 | kN1Tail | kN1F2 | kN1Oracle | kN1Neg | kN1E16;
inline constexpr const char* kN1BitNames[7] = {"s0", "tail", "f2", "census", "oracle", "neg", "e16"};
inline std::string N1BitsText(uint32_t bits) {
  if (!bits) return "0";
  std::string s;
  for (uint32_t i = 0; i < 7; ++i)
    if (bits >> i & 1u) {
      if (!s.empty()) s += '|';
      s += kN1BitNames[i];
    }
  if (bits & ~kN1Known) s += s.empty() ? "?" : "|?";
  return s;
}

// ---- the latch (dependencies enforced; unknown / missing dependency logged and dropped) --------------------
enum N1LatchRefuse : uint8_t {
  kLrUnknown = 0,  // a bit outside kN1Known
  kLrDepends,      // 2 without 1, 4 without 2, 32 without 16, 16 without an item to test, 64 without 1
  kLrNotBuilt,     // 2 / 4 / 64 in this build
  kLrCeiling,      // debug.gta4.nfg_ceiling != 0 (validator: never both): every GPU bit
  kLrNoTimestamps, // no frame timestamps on the queue (no GPU bit without its trip)
  kLrTripped,      // the trip dropped the bits until the cvar changes
  kLrCount
};
inline constexpr const char* kN1LatchRefuseNames[kLrCount] = {"unknown", "depends", "not_built", "ceiling", "no_ts",
                                                               "tripped"};
struct N1Latched {
  uint32_t bits = 0;                       // what the frame runs with
  std::array<uint32_t, kLrCount> refused{};  // the bits dropped, per reason
};
// ceiling: a ceiling bit that refuses the GPU bits (quest_nfg::CeilDirty - outside the clean t1 / p2only set);
// any_ceiling: any ceiling bit at all (a clean one keeps S0 / TAIL but refuses F2: F2 elides the T1 the t1 arm skips
// and would defer it past the arm's guard).
inline N1Latched N1Latch(uint32_t cvar, uint32_t built, bool ceiling, bool have_ts, bool tripped,
                         bool any_ceiling = false) {
  N1Latched o;
  uint32_t b = cvar;
  o.refused[kLrUnknown] = b & ~kN1Known;
  b &= kN1Known;
  const auto drop = [&](uint32_t mask, N1LatchRefuse why) {
    o.refused[why] |= b & mask;
    b &= ~mask;
  };
  drop(~built & kN1Known, kLrNotBuilt);
  // dependencies, in order (a dropped base drops its dependants)
  if (!(b & kN1S0)) drop(kN1Tail | kN1E16, kLrDepends);
  if (!(b & kN1Tail)) drop(kN1F2, kLrDepends);
  if (!(b & (kN1S0 | kN1Tail | kN1F2))) drop(kN1Oracle, kLrDepends);
  if (!(b & kN1Oracle)) drop(kN1Neg, kLrDepends);
  if (ceiling) drop(kN1Gpu, kLrCeiling);
#if M56_MUTANT != 7
  if (any_ceiling) drop(kN1F2, kLrCeiling);
#endif
  if (tripped) drop(kN1Gpu, kLrTripped);
  if (!have_ts) drop(kN1Gpu, kLrNoTimestamps);
  o.bits = b;
  return o;
}

// ---- refusal reasons, in priority order (the first that holds is the frame's reason) ------------------------------
enum NdN1Reason : uint8_t {
  kRsOk = 0,
  kRsOff,             // the bit is clear
  kRsXrInactive,      // quest_xr::Active() false (nothing reads E)
  kRsCeiling,         // an N0 ceiling bit is latched
  kRsTrip,            // dropped by the trip
  kRsHdrOutput,       // HDR swapchain output
  kRsOutputMode,      // output_mode not in {0x4C, 0x0C, 0x44, 0x04} (FXAA 0x10, SSAA 0x20, SMAA, spatial-edge AA)
  kRsTemporal,        // the temporal / generated-pair present path
  kRsUsesPresenter,   // an earlier legacy uses_presenter draw this frame wrote 885
  kRsDiag,            // a diagnostic reader of 885 (fire, bulb, content probe, CaptureGuestOutputImage request)
  kRsExtent,          // the guest output extent differs from the XR ring extent (the LINEAR blit path)
  kRsG3,              // G3 direct write on (G3TryWrite keys on the guest image)
  kRsNoEye,           // no E (creation failed / not yet created)
  kRsPeripheryInit,   // E has not had a whole-eye write since its periphery was last invalidated
  kRsRefused,         // the present itself was refused or failed (stale / flash guard, no pipeline)
  // ---- TAIL / F2 (dry run in this build: bit 8) ----
  kRsNotBuilt,        // TAIL / F2 are not built in this build
  kRsNoComposite,     // NdFinalCompositeIndex: no final composite in the frame
  kRsTemporalComposite,
  kRsWholeEye,        // whole-eye frames always run the legacy tail
  kRsWindowChanged,   // the eye window differs from the last frame's
  kRsA11Predict,      // the last command is not the frontbuffer resolve matching present / A11 predictable rejects /
                      // a planned resolve swap
  kRsFlashGuard,      // present_flash_guard == 2 or present_stale_guard != 0 (stored surfaces shown on later frames)
  kRsExtra813,        // another reader / writer of 813 in (T4, final)
  kRsT4SharedScope,   // T4 would continue an open 813 scope or a pending-clear scope
  kRsT4Coverage,      // T4 may leave a pixel of 813 unwritten: viewport / scissor short of the target, a depth /
                      // stencil / alpha test or alpha-to-mask (N1T4Covers)
  kRsWarm,           // an RGBA8 pipeline variant is missing for a draw in [T4, final]
  kRsXrw,             // the XRW debug copy is on
  kRsTwoQueue,        // separated=1 (the debt rule needs one queue)
  kRsOracleFrame,     // a diag / oracle frame
  kRsT1Exp,           // F2: T1's resolve exponent != 1
  kRsT1Shape,         // F2: T1 not a 1:1 full-rect XenosFloat16Pack resolve, or 823's fetch differs
  // (F2 as built) the lazy-T1 rule: 823 read (other than by T4) or written after T1, or 813 written between T1 and T4
  // (T1 recorded late at T4 would then read another picture, or a reader would see a stale 823)
  kRsF2Lazy,
  // the HdrTap module of T4's pixel shader is not proven at the HDR stage, or the walk could not prepare T4's 813
  // binding (not the paged indexed backend / a working-set failure / no 813 surface view)
  kRsF2Module,
  kRsCount
};
inline constexpr const char* kN1ReasonNames[kRsCount] = {
    "ok",        "off",        "xr_inactive", "ceiling",     "trip",         "hdr_output",     "output_mode",
    "temporal",  "uses_presenter", "diag",    "extent",      "g3",           "no_eye",         "periphery_init",
    "refused",   "not_built",  "no_composite", "temporal_composite", "whole_eye", "window_changed", "a11_predict",
    "flash_guard", "extra_813", "t4_shared_scope", "t4_coverage", "warm", "xrw",         "two_queue",      "oracle_frame",
    "t1_exp",    "t1_shape",   "f2_lazy",    "f2_module"};
inline const char* N1ReasonName(uint32_t r) { return r < kRsCount ? kN1ReasonNames[r] : "?"; }

// output_mode as RecordPresent builds it: 1 hdr | aa bits (2 spatial edge, 16 FXAA) | 32 SSAA | 4 srgb-encoded source |
// 8 dither | 64 unorm8 frontbuffer source. S0 takes 0x4C / 0x0C and, counted apart, the dither-off 0x44 / 0x04: the
// UNORM store rounds either way. Anything else is refused.
inline constexpr bool N1OutputModeOk(uint32_t mode) { return (mode & ~(64u | 8u)) == 4u; }
inline constexpr bool N1OutputModeDitherOff(uint32_t mode) { return N1OutputModeOk(mode) && !(mode & 8u); }

// The facts of one present (S0) and of the frame's tail (TAIL / F2 dry run).
struct N1Facts {
  uint32_t bits = 0;                 // the latched gta4_quest_n1 bits
  bool xr_active = false, ceiling = false, tripped = false;
  bool hdr_output = false;
  uint32_t output_mode = 0x4Cu;
  bool temporal = false, uses_presenter = false, diag = false;
  bool extent_mismatch = false, g3 = false;
  bool have_eye = false, periphery_valid = false, whole_eye = false;
  // TAIL / F2 (dry run)
  bool composite = false, temporal_composite = false, window_changed = false, a11_predict = false;
  bool flash_guard = false, extra_813 = false, t4_shared_scope = false, t4_uncovered = false, warm_missing = false;
  bool xrw = false;
  bool two_queue = false, oracle_frame = false, t1_exp = false, t1_shape = false;
  bool f2_lazy = false, f2_module = false;  // (the walk plan's lazy-T1 rule / the module + 813 binding)
  uint32_t built = kN1Built;
};
struct N1Decision {
  NdN1Reason s0 = kRsOff, tail = kRsOff, f2 = kRsOff;
  bool take_s0() const { return s0 == kRsOk; }
  bool take_tail() const { return tail == kRsOk; }
  bool take_f2() const { return f2 == kRsOk; }
};
// S0's reason for this present. A whole-eye frame lifts periphery_init (it writes the whole of E).
inline NdN1Reason N1DecideS0(const N1Facts& f) {
  if (!(f.bits & kN1S0)) return kRsOff;
  if (!f.xr_active) return kRsXrInactive;
  if (f.ceiling) return kRsCeiling;
  if (f.tripped) return kRsTrip;
  if (f.hdr_output) return kRsHdrOutput;
  if (!N1OutputModeOk(f.output_mode)) return kRsOutputMode;
  if (f.temporal) return kRsTemporal;
  if (f.uses_presenter) return kRsUsesPresenter;
  if (f.diag) return kRsDiag;
  if (f.extent_mismatch) return kRsExtent;
  if (f.g3) return kRsG3;
  if (!f.have_eye) return kRsNoEye;
  if (!f.periphery_valid && !f.whole_eye) return kRsPeripheryInit;
  return kRsOk;
}
// TAIL: every S0 reason, then its own ("Plan"). evaluate_unbuilt = the census dry run: the not_built gate is
// skipped so the line shows what the frame WOULD refuse for.
inline NdN1Reason N1DecideTail(const N1Facts& f, bool evaluate_unbuilt) {
  const bool wanted = (f.bits & kN1Tail) || (evaluate_unbuilt && (f.bits & kN1Census));
  if (!wanted) return kRsOff;
  if (!evaluate_unbuilt && !(f.built & kN1Tail)) return kRsNotBuilt;
  N1Facts g = f;
  g.bits |= kN1S0;  // (S0's reasons apply whether or not bit 1 is set on a dry run)
  const NdN1Reason s0 = N1DecideS0(g);
  if (s0 != kRsOk) return s0;
  if (!f.composite) return kRsNoComposite;
  if (f.temporal_composite) return kRsTemporalComposite;
  if (f.whole_eye) return kRsWholeEye;
  if (f.window_changed) return kRsWindowChanged;
  if (f.a11_predict) return kRsA11Predict;
  if (f.flash_guard) return kRsFlashGuard;
  if (f.extra_813) return kRsExtra813;
  if (f.t4_shared_scope) return kRsT4SharedScope;
  if (f.t4_uncovered) return kRsT4Coverage;
  if (f.warm_missing) return kRsWarm;
  if (f.xrw) return kRsXrw;
  if (f.two_queue) return kRsTwoQueue;
  if (f.oracle_frame) return kRsOracleFrame;
  return kRsOk;
}
// F2's own periphery rule, not only TAIL's: the lazy T1 leaves 823's window raw (x1, unsanitized) and 813 / 823
// outside the window are written only on whole-eye frames, which record T1 - so F2 never takes a whole-eye frame or
// one whose eye window moved (the periphery the stock fog's outer taps and the legacy T4 read would be stale),
// whatever TAIL decides. Today TAIL refuses both first; this keeps F2 safe if TAIL ever admits them.
inline NdN1Reason N1F2Periphery(const N1Facts& f) {
  if (f.whole_eye) return kRsWholeEye;
  if (f.window_changed) return kRsWindowChanged;
  return kRsOk;
}
inline NdN1Reason N1DecideF2(const N1Facts& f, bool evaluate_unbuilt) {
  const bool wanted = (f.bits & kN1F2) || (evaluate_unbuilt && (f.bits & kN1Census));
  if (!wanted) return kRsOff;
  if (!evaluate_unbuilt && !(f.built & kN1F2)) return kRsNotBuilt;
  const NdN1Reason tail = N1DecideTail(f, evaluate_unbuilt);
  if (tail != kRsOk) return tail;
  const NdN1Reason periphery = N1F2Periphery(f);
  if (periphery != kRsOk) return periphery;
  if (f.t1_exp) return kRsT1Exp;
  if (f.t1_shape) return kRsT1Shape;
  if (f.f2_lazy) return kRsF2Lazy;
  if (f.f2_module) return kRsF2Module;
  return kRsOk;
}
inline N1Decision NdN1Decide(const N1Facts& f) {
  N1Decision d;
  d.s0 = N1DecideS0(f);
  d.tail = N1DecideTail(f, false);
  d.f2 = N1DecideF2(f, false);
  return d;
}

// ---- fp16 / UNORM8 conversions (the models) --------------------------------------------------------------------
// float -> fp16 -> float; rtz = round toward zero (else to nearest even); clamps to +-65504 (the finite range).
inline float N1Half(float v, bool rtz = false) {
  if (std::isnan(v)) return v;
  const float a = std::fabs(v);
  if (a == 0.0f) return v;
  const float sign = v < 0.0f ? -1.0f : 1.0f;
  if (a >= 65504.0f) return sign * 65504.0f;
  int e = 0;
  const double m = std::frexp(double(a), &e);
  const int bits = e - 1 >= -14 ? 11 : 11 - (-14 - (e - 1));
  if (bits <= 0) {  // below half the smallest subnormal step (2^-25): 0, or 2^-24 above the tie (RNE: the tie -> 0)
    return rtz || a <= float(std::ldexp(1.0, -25)) ? 0.0f * sign : sign * float(std::ldexp(1.0, -24));
  }
  const double scale = std::ldexp(1.0, bits);
  double q = m * scale;
  const double fl = std::floor(q), fr = q - fl;
  q = rtz ? fl : fr > 0.5 ? fl + 1.0 : fr < 0.5 ? fl : (std::fmod(fl, 2.0) == 0.0 ? fl : fl + 1.0);
  return sign * float(std::ldexp(q / scale, e));
}
// float in any range -> UNORM8 code: clamp to [0, 1], then round to nearest (ties up) or toward zero. NaN -> 0 [A].
inline uint8_t N1Unorm8(float v, bool rtz = false) {
  if (!(v > 0.0f)) return 0;
  if (v >= 1.0f) return 255;
  const double x = double(v) * 255.0;
  return uint8_t(rtz ? std::floor(x) : std::floor(x + 0.5));
}
// hdr_present_ps.glsl display_dither: one half code either way, anchored to the output pixel.
inline float N1Dither(int32_t x, int32_t y, float amplitude = 1.0f) {
  const float d = float(x) * 0.75487766f + float(y) * 0.56984029f;
  const float noise = d - std::floor(d);
  return (noise * (1.0f / 255.0f) - (0.5f / 255.0f)) * amplitude;
}

// fp32 -> fp16 toward zero, the way the S0t module does it in the shader (uintBitsToFloat(floatBitsToUint(v) &
// 0xFFFFE000u)): exact fp16 RTZ for |v| >= 2^-14 (the fp16 normal range); below it the mask keeps a finer grid than
// fp16's subnormals, which never matters at UNORM8 codes (2^-14 = 0.016 code: code 0 under RN and RTZ alike).
inline float N1Trunc16(float v) {
  uint32_t u = 0;
  std::memcpy(&u, &v, sizeof(u));
  u &= 0xFFFFE000u;
  float t = 0.0f;
  std::memcpy(&t, &u, sizeof(t));
  return t;
}

// ---- S0 tail model ( "Tail model"): legacy vs S0 code of one channel at 0x4C ---------------------------
// legacy: e = clamp(k / 255 + dither) -> fp16 store (rne / rtz) -> NEAREST blit to UNORM8 (rn / rtz);
// S0:     e (fp32) -> UNORM8 attachment store (rn / rtz); S0x: e -> fp16 round trip (RNE) first; S0t: e -> fp16 RTZ
// (N1Trunc16) first.
struct N1StoreRules {
  bool fp16_rtz = false;   // T7's fp16 attachment store rounds toward zero
  bool blit_rtz = false;   // the fp16 -> UNORM8 blit rounds toward zero
  bool store_rtz = false;  // the UNORM8 attachment store rounds toward zero
};
// debug.gta4.n1_rules bits (1 fp16 store RTZ, 2 blit RTZ, 4 UNORM store RTZ) -> rules.
inline constexpr N1StoreRules N1RulesFromBits(uint32_t bits) {
  return N1StoreRules{(bits & 1u) != 0, (bits & 2u) != 0, (bits & 4u) != 0};
}
// The O-S0 gate's model when debug.gta4.n1_rules is unset or empty : bit 1, T7's fp32 -> fp16 attachment store
// truncates. Measured by O-S0 (1482 samples on the Quest 3): every diff is one code (dgt1 = 0) and the |d| = 1 share
// per band is ~2x the round-to-nearest model in bands 1 / 2 with the band-2 excess the RTZ per-code sawtooth predicts
// for a falling histogram (RN and a symmetric double rounding cannot reach it); the blit and the UNORM8 store follow
// one rule (a mixed pair gives ~50 %). The fmt8 probe (run_g2_fmt8.sh fmt8) settles bits 2 / 4 (both or neither): set
// debug.gta4.n1_rules to 1 | its bits.
inline constexpr uint32_t kN1DefaultRules = 1u;
// The S0 module variant (gta4_quest_n1_variant): 0 today's hdr_present_ps, 1 S0x (fp16 round trip, RNE in the model),
// 2 S0t (fp16 truncation in the shader: exact against T7's RTZ fp16 store when the blit and the UNORM8 store share a
// rule - rules 1 and 7).
enum N1Variant : uint32_t { kN1VarPlain = 0, kN1VarS0x = 1, kN1VarS0t = 2, kN1VarCount = 3 };
inline constexpr const char* kN1VariantNames[kN1VarCount] = {"plain", "s0x", "s0t"};
inline float N1Encoded(uint32_t k, int32_t x, int32_t y, float dither_amplitude = 1.0f) {
  const float e = float(k) * (1.0f / 255.0f) + N1Dither(x, y, dither_amplitude);
  return std::clamp(e, 0.0f, 1.0f);
}
inline uint8_t N1LegacyCode(float e, const N1StoreRules& r) { return N1Unorm8(N1Half(e, r.fp16_rtz), r.blit_rtz); }
inline uint8_t N1S0Code(float e, const N1StoreRules& r, uint32_t variant) {
  const float v = variant == kN1VarS0x ? N1Half(e, false) : variant == kN1VarS0t ? N1Trunc16(e) : e;
  return N1Unorm8(v, r.store_rtz);
}
// The c4 control's colour code: the variant's step, then + 0.5 / 255 (BIAS module), the UNORM8 store. Against the
// legacy code, when the blit and the UNORM8 store share a rule (rules 0 / 1 / 6 / 7: the measured class): 0 or +1
// (never down, never 2 - the fp16 step moves e by < 0.13 code); a mixed pair can reach 2.
inline uint8_t N1S0BiasCode(float e, const N1StoreRules& r, uint32_t variant) {
  const float v = variant == kN1VarS0x ? N1Half(e, false) : variant == kN1VarS0t ? N1Trunc16(e) : e;
  return N1Unorm8(v + 0.5f / 255.0f, r.store_rtz);
}
// Expected share of |d| = 1 per luminance band (k / 64) over k = 0..255 and a W x H pixel patch of the dither pattern;
// max_d = the largest |d| seen (the model's own max, expected <= 1).
// Per reference code c (the legacy code, the compare's banding): p_rgb[c] = P(|d| = 1 | ref = c) of a dithered colour
// channel (0x4C, k uniform near c), p_a[c] the same for an undithered channel (alpha, which the present never dithers:
// e = k / 255). The share per band of a uniform k (`share`) is not the share of a scene: within a band p_rgb[c] is a
// sawtooth (period 16 codes in band 1, 32 in band 2; under fp16 RTZ 0.3 % ... 12 % in band 2), so a scene's histogram
// moves the band's share by several points. The gate weights p by the sample's own reference histogram
// (N1ExpectedShare).
// `down` = the model's diffs with the S0 code BELOW the legacy code (dithered and alpha). Under rules 1 and 7 legacy =
// U8(trunc16(e)) <= U8(e) for every variant, so down = 0: every oracle diff must be E = 885 + 1 - the one fact that
// tells a truncating fp16 store from a symmetric rounding (equal shares, ~half the diffs down). The gate checks it
// (N1JudgeS0Detail kFwDown). max_d == 0 = the exact class (S0t under rules 1 / 7, S0x under rules 0): any diff fails
// (kFwExact).
// Limitation (kept): p_rgb[c] is conditioned on the reference code under a uniform k, i.e. it assumes the scene's
// histogram is locally flat; on a steep one (a decay of ~8 codes) p moves by up to ~10 % relative (~1 point in band 2).
struct N1TailModel {
  std::array<double, 4> share{};
  std::array<uint64_t, 4> n{}, d1{};
  uint64_t down = 0;
  uint32_t max_d = 0;
  std::array<double, 256> p_rgb{}, p_a{};
  bool Exact() const { return max_d == 0; }
  bool DownFree() const { return down == 0; }
};
inline N1TailModel N1ModelS0(const N1StoreRules& r, uint32_t variant, int32_t patch = 64) {
  N1TailModel m;
  std::array<uint64_t, 256> cn{}, cd{};
  for (uint32_t k = 0; k < 256; ++k)
    for (int32_t y = 0; y < patch; ++y)
      for (int32_t x = 0; x < patch; ++x) {
        const float e = N1Encoded(k, x, y);
        const int a = N1LegacyCode(e, r), b = N1S0Code(e, r, variant);
        const uint32_t d = uint32_t(std::abs(a - b));
        const uint32_t band = k >> 6;
        ++m.n[band];
        ++cn[size_t(a)];
        if (d == 1) {
          ++m.d1[band];
          ++cd[size_t(a)];
        }
        if (b < a) ++m.down;
        m.max_d = std::max(m.max_d, d);
      }
  for (int i = 0; i < 4; ++i) m.share[i] = m.n[i] ? double(m.d1[i]) / double(m.n[i]) : 0.0;
  for (size_t c = 0; c < 256; ++c) m.p_rgb[c] = cn[c] ? double(cd[c]) / double(cn[c]) : 0.0;
  // undithered: e = k * (1 / 255) as hdr_present_ps computes it (frontbuffer_unorm8 / an RGBA8 texel)
  std::array<uint64_t, 256> an{}, ad{};
  for (uint32_t k = 0; k < 256; ++k) {
    const float e = float(k) * (1.0f / 255.0f);
    const int a = N1LegacyCode(e, r), b = N1S0Code(e, r, variant);
    const uint32_t d = uint32_t(std::abs(a - b));
    ++an[size_t(a)];
    if (d == 1) ++ad[size_t(a)];
    if (b < a) ++m.down;
    m.max_d = std::max(m.max_d, d);
  }
  for (size_t c = 0; c < 256; ++c) m.p_a[c] = an[c] ? double(ad[c]) / double(an[c]) : 0.0;
  return m;
}

// ---- the O-S0 compare: ring bytes vs reference bytes, RGBA8 ---------------------------------------------
struct N1DiffStats {
  uint64_t n = 0;                    // channels compared
  uint64_t d1 = 0, dgt1 = 0;         // |d| = 1, |d| > 1
  uint64_t up = 0;                   // |d| = 1 with the tested code above the reference (oracle: E > 885)
  uint32_t max_d = 0;
  std::array<uint64_t, 4> band_n{}, band_d1{};  // by the reference code band (code >> 6)
  // the reference code histogram: colour channels (r, g, b) and alpha apart (alpha is never dithered)
  std::array<uint32_t, 256> hist_rgb{}, hist_a{};
  double share(int band) const { return band_n[size_t(band)] ? double(band_d1[size_t(band)]) / double(band_n[size_t(band)]) : 0.0; }
  // The direction of the one-code diffs: ~1.0 = the tested path rounds up against the reference everywhere (the S0
  // oracle under a truncating fp16 store), ~0.5 = symmetric (round-to-nearest double rounding).
  // (0 without one-code diffs - an exact S0t sample; the lines print `up=-` then, not 0.00)
  double up_share() const { return d1 ? double(up) / double(d1) : 0.0; }
  uint64_t down() const { return d1 - up; }  // |d| = 1 with the tested code below the reference
  // (the presenter compares a sample in row chunks; the chunks' stats add up to the one-shot stats)
  void Add(const N1DiffStats& o) {
    n += o.n;
    d1 += o.d1;
    dgt1 += o.dgt1;
    up += o.up;
    max_d = std::max(max_d, o.max_d);
    for (size_t i = 0; i < 4; ++i) {
      band_n[i] += o.band_n[i];
      band_d1[i] += o.band_d1[i];
    }
    for (size_t c = 0; c < 256; ++c) {
      hist_rgb[c] += o.hist_rgb[c];
      hist_a[c] += o.hist_a[c];
    }
  }
};
// rect = [x0, x1) x [y0, y1) clamped to the image; rows of `w` RGBA8 texels. Alpha is compared too (banded by its own
// code), as the blit converts it the same way. (the reference histogram is built for every texel, also on rows memcmp
// finds equal - ~1.5-2x the old per-chunk CPU, oracle / NEG runs only.)
inline N1DiffStats NdN1DiffStats(const uint8_t* ring, const uint8_t* ref, uint32_t w, uint32_t h, uint32_t x0 = 0,
                                 uint32_t y0 = 0, uint32_t x1 = UINT32_MAX, uint32_t y1 = UINT32_MAX) {
  N1DiffStats s;
  x1 = std::min(x1, w);
  y1 = std::min(y1, h);
  for (uint32_t y = y0; y < y1; ++y) {
    const uint8_t* a = ring + (size_t(y) * w + x0) * 4;
    const uint8_t* b = ref + (size_t(y) * w + x0) * 4;
    const size_t count = size_t(x1 > x0 ? x1 - x0 : 0) * 4;
    for (size_t i = 0; i < count; i += 4) {
      ++s.hist_rgb[b[i]];
      ++s.hist_rgb[b[i + 1]];
      ++s.hist_rgb[b[i + 2]];
      ++s.hist_a[b[i + 3]];
    }
    s.n += count;
    if (std::memcmp(a, b, count) == 0) continue;
    for (size_t i = 0; i < count; ++i) {
      const uint32_t d = uint32_t(std::abs(int(a[i]) - int(b[i])));
      if (d == 1) {
        ++s.d1;
        ++s.band_d1[b[i] >> 6];
        if (a[i] > b[i]) ++s.up;
      } else if (d > 1) {
        ++s.dgt1;
      }
      s.max_d = std::max(s.max_d, d);
    }
  }
  for (size_t c = 0; c < 256; ++c) s.band_n[c >> 6] += uint64_t(s.hist_rgb[c]) + s.hist_a[c];
  return s;
}
// The model's |d| = 1 share of a band for THIS sample: p_rgb / p_a weighted by the sample's reference
// histogram. Stats without a histogram (built by hand) fall back to the uniform-k band share.
inline double N1ExpectedShare(const N1DiffStats& s, const N1TailModel& m, int band) {
  const size_t b = size_t(band);
  if (!s.band_n[b]) return 0.0;
  double expect = 0.0;
  uint64_t seen = 0;
  for (size_t c = b * 64; c < b * 64 + 64; ++c) {
    expect += double(s.hist_rgb[c]) * m.p_rgb[c] + double(s.hist_a[c]) * m.p_a[c];
    seen += uint64_t(s.hist_rgb[c]) + s.hist_a[c];
  }
  return seen ? expect / double(seen) : m.share[b];
}
// The shift control's vacuity: the reference against itself shifted right by one texel (max |d| <= 1 = flat: a 1 px
// shift cannot be seen). Rows [y0, y1) (the chunked compare).
inline uint32_t N1ShiftMax(const uint8_t* ref, uint32_t w, uint32_t h, uint32_t y0 = 0, uint32_t y1 = UINT32_MAX) {
  uint32_t m = 0;
  y1 = std::min(y1, h);
  for (uint32_t y = y0; y < y1; ++y)
    for (uint32_t x = 1; x < w; ++x)
      for (uint32_t c = 0; c < 3; ++c) {
        const size_t i = (size_t(y) * w + x) * 4 + c;
        m = std::max(m, uint32_t(std::abs(int(ref[i]) - int(ref[i - 4]))));
      }
  return m;
}

// ---- oracle verdicts (gate "max |d| <= 1" and "share <= model + 2 points" per band) -----------------------
// "model" = the measured rule's model weighted by the sample's reference histogram (N1ExpectedShare); the slack
// stays 2 points.
enum N1Verdict : uint8_t { kVdPass = 0, kVdFail, kVdVacuous, kVdInvalid, kVdCount };
inline constexpr const char* kN1VerdictNames[kVdCount] = {"PASS", "FAIL", "VACUOUS", "INVALID"};
inline constexpr uint64_t kN1BandMin = 4096;  // channels a band needs before its share is judged
// Why a sample FAILed, in the order judged: max |d| > 1; the exact class (model max_d 0) with any diff; a down-free
// model (rules 1 / 7) with more than N1DownTolerance one-code diffs going down (tested < reference); a band's share
// above the weighted model + slack.
enum N1FailWhy : uint8_t { kFwNone = 0, kFwMax, kFwExact, kFwDown, kFwShare, kFwCount };
inline constexpr const char* kN1FailWhyNames[kFwCount] = {"-", "max", "exact", "down", "share"};
// Down diffs a down-free model tolerates: 1 % of the one-code diffs, at least 16 channels (a symmetric rounding puts
// ~50 % of them down, a wrong-sign S0 defect most of them).
inline constexpr uint64_t N1DownTolerance(uint64_t d1) { return d1 / 100u > 16u ? d1 / 100u : 16u; }
struct N1Judgement {
  N1Verdict v = kVdInvalid;
  N1FailWhy why = kFwNone;
  int band = -1;  // kFwShare: the first band over its model
};
inline N1Judgement N1JudgeS0Detail(const N1DiffStats& s, const N1TailModel& model, double slack = 0.02) {
  N1Judgement j;
  if (!s.n) return j;
  j.v = kVdFail;
  if (s.max_d > 1) {
    j.why = kFwMax;
    return j;
  }
  if (model.Exact() && (s.d1 || s.dgt1)) {
    j.why = kFwExact;
    return j;
  }
  if (model.DownFree() && s.down() > N1DownTolerance(s.d1)) {
    j.why = kFwDown;
    return j;
  }
  for (int b = 0; b < 4; ++b)
    if (s.band_n[size_t(b)] >= kN1BandMin && s.share(b) > N1ExpectedShare(s, model, b) + slack) {
      j.why = kFwShare;
      j.band = b;
      return j;
    }
  j.v = kVdPass;
  return j;
}
inline N1Verdict N1JudgeS0(const N1DiffStats& s, const N1TailModel& model, double slack = 0.02) {
  return N1JudgeS0Detail(s, model, slack).v;
}
// No band large enough to judge its share (kN1BandMin).
inline bool N1NoBandJudged(const N1DiffStats& s) {
  for (size_t b = 0; b < 4; ++b)
    if (s.band_n[b] >= kN1BandMin) return false;
  return true;
}
// Negative controls (bit 32): c1 a 1 px copy shift, c2 the dither x4 module, c3 a stale E, c4 the half-code bias module
// (+0.5 / 255 on the SDR colour after the variant's own step: about half of the colour channels one code UP, never two
// - the one control only the share check can see; c1 / c2 / c3 are seen through max |d| > 1).
// A control must make the compare FAIL ("seen"); c4 is ok only when the FAIL is the share check (or, for an
// exact-class variant, the exact check) - seen through max or down it is BLIND (the module is not a one-code control),
// vacuous only when no band holds kN1BandMin channels. Vacuous: c1 on a reference without a 1 px gradient > 1 code; c3 when the stale E equals the
// fresh reference within 1 code (the scene did not change: E's previous contents = the reference).
// (c3's vacuity is decided by the judged compare itself, so in-engine c3 can never be BLIND. The gate lives in the
// validator: run_validate --n1-neg requires c3 ok > 0 and ok >= half of the c3 samples on the drive ghost - a lap
// always moves between E's last write and the sample - and reports the vacuous share. A c3 whose check silently read
// 885 would then show 0 ok and FAIL.)
enum N1Control : uint8_t { kCtlNone = 0, kCtlShift = 1, kCtlDither4 = 2, kCtlStale = 3, kCtlBias = 4, kCtlCount };
inline constexpr const char* kN1ControlNames[kCtlCount] = {"none", "c1_shift", "c2_dither4", "c3_stale", "c4_bias"};
enum N1ControlVerdict : uint8_t { kCvOk = 0, kCvBlind, kCvVacuous, kCvCount };
inline constexpr const char* kN1ControlVerdictNames[kCvCount] = {"ok", "blind", "vacuous"};
inline N1ControlVerdict N1JudgeControl(N1Control c, const N1DiffStats& s, const N1TailModel& model,
                                       uint32_t ref_shift_max) {
  if (c == kCtlBias) {
    const N1Judgement j = N1JudgeS0Detail(s, model);
    if (j.v == kVdFail && (j.why == kFwShare || j.why == kFwExact)) return kCvOk;
    if (j.v != kVdFail && !model.Exact() && N1NoBandJudged(s)) return kCvVacuous;
    return kCvBlind;
  }
  const bool seen = N1JudgeS0(s, model) == kVdFail;
  if (c == kCtlShift && ref_shift_max <= 1) return kCvVacuous;
  if (c == kCtlStale && !seen) return kCvVacuous;  // (the stale E equals the fresh reference: nothing to see)
  return seen ? kCvOk : kCvBlind;
}
struct N1OracleTally {
  uint64_t samples = 0;
  std::array<uint64_t, kVdCount> v{};
  std::array<std::array<uint64_t, kCvCount>, kCtlCount> ctl{};
  uint64_t d1 = 0, n = 0;
  uint32_t max_d = 0;
  void Add(N1Verdict verdict, const N1DiffStats& s) {
    ++samples;
    ++v[verdict];
    d1 += s.d1;
    n += s.n;
    max_d = std::max(max_d, s.max_d);
  }
  void AddControl(N1Control c, N1ControlVerdict cv) { ++ctl[c][cv]; }
  // The window's verdict: FAIL if any sample failed, PASS with >= 1 sample and none failed, VACUOUS with none.
  N1Verdict Window() const {
    if (v[kVdFail]) return kVdFail;
    if (v[kVdPass]) return kVdPass;
    if (v[kVdInvalid]) return kVdInvalid;
    return kVdVacuous;
  }
};

// The XRW XR-1 plan's `oracle` input: an N1 sample frame forces the full slot copy, as the R10-post oracle does - the
// O-S0 / control compare covers the whole image, and a windowed copy keeps stale periphery from the slot's earlier
// copies outside the rect (spurious FAILs; every control "seen" whether or not its damage applied).
inline constexpr bool N1XrwFullCopy(uint32_t r10_oracle_n, uint8_t n1_sample) { return r10_oracle_n != 0 || n1_sample != 0; }
// The compared rect's left edge per sample kind (1 oracle, 2 c1, 3 c2, 4 c3): c1's check copy writes dst [shift, w)
// only (N1CopyRegion with shift 1), so column 0 of the check image holds an earlier check's (or undefined) texels and
// is not compared.
inline constexpr uint32_t N1CompareX0(uint8_t kind) { return kind == 2 ? 1u : 0u; }
// One sample's compare spread over presenter calls (a whole-eye per-byte diff of two eyes is tens of MB of work - too
// much for one call under ring_mutex). The check buffer holds [ring L, ring R, check L, check R], each image_size
// bytes; the oracle (kind 1) tests the ring (E) against the check (885), a control the check (damaged E) against the
// ring (885). Step compares at most budget_bytes of rows per call; when an eye completes it fills `done` and returns
// true (one eye per call at most); `active` drops after the last eye.
struct N1EyeResult {
  uint32_t eye = 0, x0 = 0, shift_max = 0;
  N1DiffStats st;
};
struct N1CheckEval {
  bool active = false;
  uint8_t kind = 0;
  uint32_t eyes = 1, eye = 0, row = 0, w = 0, h = 0;
  N1DiffStats st;
  uint32_t shift_max = 0;
  void Begin(uint8_t sample_kind, uint32_t eye_count, uint32_t width, uint32_t height) {
    *this = N1CheckEval{};
    kind = sample_kind;
    eyes = std::clamp<uint32_t>(eye_count, 1u, 2u);
    w = width;
    h = height;
    active = w != 0 && h != 0;
  }
  bool Step(const uint8_t* bytes, size_t image_size, uint64_t budget_bytes, N1EyeResult& done) {
    if (!active || !bytes) return false;
    const uint8_t* ring = bytes + image_size * eye;
    const uint8_t* check = bytes + image_size * (2 + eye);
    const uint8_t* test = kind == 1 ? ring : check;
    const uint8_t* ref = kind == 1 ? check : ring;
    const uint64_t row_bytes = uint64_t(w) * 4u;
    const uint32_t rows = uint32_t(std::clamp<uint64_t>(budget_bytes / std::max<uint64_t>(row_bytes, 1u), 1u, h));
    const uint32_t y1 = std::min(h, row + rows);
    const uint32_t x0 = N1CompareX0(kind);
    st.Add(NdN1DiffStats(test, ref, w, h, x0, row, w, y1));
    if (kind == 2) shift_max = std::max(shift_max, N1ShiftMax(ref, w, h, row, y1));
    row = y1;
    if (row < h) return false;
    done.eye = eye;
    done.x0 = x0;
    done.st = st;
    done.shift_max = kind == 2 ? shift_max : 99u;
    st = N1DiffStats{};
    shift_max = 0;
    row = 0;
    if (++eye >= eyes) active = false;
    return true;
  }
};

// The XR side's O-S0 tallies as raw words (quest_xr::N1OracleTotals; the renderer and quest_xr.cpp include this
// header in different namespaces, so no struct crosses the boundary): [kXwVerdict + v] PASS / FAIL / VACUOUS / INVALID
// per eye sample of the oracle, [kXwCtl + 3 * (c - 1) + cv] control c (1 c1, 2 c2, 3 c3, 4 c4) verdict cv (ok / blind /
// vacuous), then the kCopy XR-1 copies, the sample frames skipped (another check pending), the oracle's |d| = 1
// channels, compared channels and max |d|, then the oracle's |d| = 1 channels with E above 885 (N1DiffStats::up), the
// oracle FAILs by reason [kXwWhy + why - 1] (max / exact / down / share) and kXwRules = the debug.gta4.n1_rules model
// of the last judged oracle sample + 1 (0 = none yet; a level, not a
// count: the line prints it raw, not as a window delta).
inline constexpr uint32_t kXwVerdict = 0, kXwCtl = 4, kXwCopies = 16, kXwBusy = 17, kXwD1 = 18, kXwN = 19,
                          kXwMax = 20, kXwUp = 21, kXwWhy = 22, kXwRules = 26, kXwCount = 27;
static_assert(kXwCtl + 3 * (kCtlCount - 1) == kXwCopies && kXwWhy + kFwCount - 1 == kXwRules, "kXw layout");
// The O-S0 sample byte (producer -> presenter -> XR): bits 0-2 the kind (1 oracle, 2 c1, 3 c2, 4 c3, 5 c4), bits 3-4 the
// module variant (N1Variant). Every consumer of the kind masks it (the presenter compared the whole byte, so an S0x
// sample (kind | 8) was taken for a control and an S0x c1 lost its shift).
inline constexpr uint8_t N1SampleByte(uint8_t kind, uint32_t variant) {
  return kind ? uint8_t((kind & 7u) | ((variant & 3u) << 3)) : uint8_t(0);
}
inline constexpr uint8_t N1SampleKind(uint8_t sample) { return uint8_t(sample & 7u); }
inline constexpr uint32_t N1SampleVariant(uint8_t sample) { return (uint32_t(sample) >> 3) & 3u; }

// ---- HdrTap (F2): T4's HDRSampler tap of 813 = T1's resolve of it --------------------------------
// T1 (resolve_convert_ps.glsl main): color * exp2(exponent), then sanitize_float16_color (NaN -> 0, clamp to the fp16
// finite range) when kFlagXenosFloat16Pack; the result is stored fp16 (823) and T4 samples it. F2 samples 813 (fp16)
// and applies HdrTap after the filter: clamp(isnan(t) ? 0 : t * 2, -65504, 65504). ResolveTap = T1's texel, stored.
inline float N1Sanitize(float c) { return std::isnan(c) ? 0.0f : std::clamp(c, -65504.0f, 65504.0f); }
inline float N1ResolveTexel(float texel813, int exponent) {
  return N1Half(N1Sanitize(texel813 * std::exp2(float(exponent))));
}
inline float N1HdrTap(float filtered) { return std::isnan(filtered) ? 0.0f : std::clamp(filtered * 2.0f, -65504.0f, 65504.0f); }
// The window-edge clamp: a sample coordinate clamped to [lo + 0.5, hi - 0.5] texels of the eye window.
inline float N1EdgeClamp(float coord, float lo, float hi) { return std::clamp(coord, lo + 0.5f, hi - 0.5f); }

// ---- TAIL look models (HUD model, TAA model) --------------------------------------------------
// Xenos blend word (xenos BlendControl): colour src factor bits 0-4, op 5-7, dst factor 8-12. Factors modelled:
// ZERO 0, ONE 1, SRC_COLOR 4, 1-SRC_COLOR 5, SRC_ALPHA 6, 1-SRC_ALPHA 7, DST_COLOR 8, 1-DST_COLOR 9, DST_ALPHA 10,
// 1-DST_ALPHA 11. 0x0B0A = src * a_d + dst * (1 - a_d); 0x010A = src * a_d + dst.
inline float N1Factor(uint32_t f, float s, float sa, float d, float da) {
  switch (f) {
    case 0: return 0.0f;
    case 1: return 1.0f;
    case 4: return s;
    case 5: return 1.0f - s;
    case 6: return sa;
    case 7: return 1.0f - sa;
    case 8: return d;
    case 9: return 1.0f - d;
    case 10: return da;
    case 11: return 1.0f - da;
    default: return 1.0f;
  }
}
struct N1Px {
  float r = 0, g = 0, b = 0, a = 0;
};
// One blend of src over dst (ADD op). unorm: the RGBA8 attachment rule - src, dst and factors clamped to [0, 1], the
// result stored as a code (rtz or rn); else the fp16 attachment (no clamps, the result rounded to fp16).
inline N1Px N1Blend(uint32_t word, N1Px s, N1Px d, bool unorm, bool rtz = false) {
  const uint32_t sf = word & 0x1Fu, df = (word >> 8) & 0x1Fu;
  const auto c01 = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
  if (unorm) {
    s = {c01(s.r), c01(s.g), c01(s.b), c01(s.a)};
    d = {c01(d.r), c01(d.g), c01(d.b), c01(d.a)};
  }
  const auto ch = [&](float sc, float dc) {
    float fs = N1Factor(sf, sc, s.a, dc, d.a), fd = N1Factor(df, sc, s.a, dc, d.a);
    if (unorm) {
      fs = c01(fs);
      fd = c01(fd);
    }
    const float o = sc * fs + dc * fd;
    return unorm ? float(N1Unorm8(o, rtz)) / 255.0f : N1Half(o);
  };
  // alpha uses the same word in the census (0B0A0B0A / 010A010A: the alpha half equals the colour half)
  return {ch(s.r, d.r), ch(s.g, d.g), ch(s.b, d.b), ch(s.a, d.a)};
}
// A HUD cascade over a scene value S (all channels) with destination alpha a_d: today = fp16 blends then T7's
// Q(clamp) (round to nearest); TAIL = S stored as a code first, then UNORM8 blends. Returns |today - tail| in codes.
inline uint32_t N1HudCascadeDiff(float S, float a_d, const N1Px* hud, const uint32_t* words, int n, bool rtz = false) {
  N1Px today{S, S, S, a_d}, tail{float(N1Unorm8(S, rtz)) / 255.0f, float(N1Unorm8(S, rtz)) / 255.0f,
                                 float(N1Unorm8(S, rtz)) / 255.0f, float(N1Unorm8(a_d, rtz)) / 255.0f};
  today = {N1Half(today.r), N1Half(today.g), N1Half(today.b), N1Half(today.a)};
  for (int i = 0; i < n; ++i) {
    today = N1Blend(words[i], hud[i], today, false);
    tail = N1Blend(words[i], hud[i], tail, true, rtz);
  }
  const int a = N1Unorm8(today.r), b = int(std::lround(tail.r * 255.0f));
  return uint32_t(std::abs(a - b));
}
// The census's over-clamp predicate: a HUD-touched pixel whose TAIL result can differ by more than one code (the
// destination or the HUD source / factors outside [0, 1] where today's fp16 path keeps them).
inline bool N1HudClampSensitive(float S, float a_d, const N1Px& hud) {
  return S < 0.0f || S > 1.0f || a_d < 0.0f || a_d > 1.0f || hud.r < 0.0f || hud.r > 1.0f || hud.a < 0.0f ||
         hud.a > 1.0f;
}
// TAA LITE (model): out = mix(cur, clamp(hist, lo, hi), b), stored UNORM8 (the apply image); today cur / box are the
// fp16 scene, TAIL reads them quantised (E) and clamped. Iterated `frames` times with a constant scene; returns the
// max |today - tail| in codes over the iteration.
inline uint32_t N1TaaDrift(float cur, float lo, float hi, float b, int frames, bool rtz = false) {
  const auto q = [&](float v) { return float(N1Unorm8(v, rtz)) / 255.0f; };
  float h_today = q(cur), h_tail = q(q(cur));
  uint32_t m = 0;
  for (int i = 0; i < frames; ++i) {
    const float t = (1.0f - b) * N1Half(cur) + b * std::clamp(h_today, N1Half(lo), N1Half(hi));
    const float u = (1.0f - b) * q(cur) + b * std::clamp(h_tail, q(lo), q(hi));
    h_today = q(t);
    h_tail = q(u);
    m = std::max(m, uint32_t(std::abs(int(N1Unorm8(h_today, rtz)) - int(N1Unorm8(h_tail, rtz)))));
  }
  return m;
}

// ---- the XR-1 copy plan ("Consumer") -------------------------------------------------------------------
enum N1CopyKind : uint8_t { kCopyBlit = 0, kCopyCopy = 1 };
// kCopy needs the same extent and an RGBA8 source (the ring is R8G8B8A8_UNORM); the oracle reference `region` is
// always a blit, never combined with kCopy.
inline N1CopyKind N1CopyKindFor(bool eye_written, bool same_extent, bool region) {
  return eye_written && same_extent && !region ? kCopyCopy : kCopyBlit;
}
struct N1CopyRect {
  int32_t src_x = 0, src_y = 0, dst_x = 0, dst_y = 0;
  uint32_t w = 0, h = 0, src_layer = 0;
};
// The XRW rect (or the whole extent) as one VkImageCopy region; shift = the c1 control (dst offset +shift, width
// reduced so the copy stays inside the image).
inline N1CopyRect N1CopyRegion(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t src_layer, int32_t shift = 0) {
  N1CopyRect r;
  r.src_x = x0;
  r.src_y = y0;
  r.dst_x = x0 + shift;
  r.dst_y = y0;
  const int32_t w = x1 - x0 - shift, h = y1 - y0;
  r.w = w > 0 ? uint32_t(w) : 0u;
  r.h = h > 0 ? uint32_t(h) : 0u;
  r.src_layer = src_layer;
  return r;
}
// The P2 / prerec key: the copy's source (E or 885), its twin, layer, extent and the kind; the pose lookups key on
// pose_key (885), never on src.
struct N1CopyKey {
  uint64_t src = 0, src_right = 0, pose_key = 0;
  uint32_t right_layer = 0, w = 0, h = 0;
  uint8_t kind = kCopyBlit;
  bool operator==(const N1CopyKey& o) const {
    return src == o.src && src_right == o.src_right && pose_key == o.pose_key && right_layer == o.right_layer &&
           w == o.w && h == o.h && kind == o.kind;
  }
};

// ---- E's per-image state ("E state per mailbox image") ----------------------------------------------------
// layout_valid: E rests in SHADER_READ_ONLY after its first write (never re-discarded through UNDEFINED).
// periphery_valid: set by a whole-eye write of E (S0 dual-writes 885 there); cleared by ANY T7 write of 885 without E
// on this mailbox image (stricter than the spec's whole-eye rule: a windowed legacy frame leaves 885's window newer
// than E's, which matters when the window moves) - S0 then waits for the next whole-eye frame (periphery_init, <= 32
// frames at eye_window_refresh 32). damaged: E was drawn by the c2 control module (never shown; its periphery invalid).
// The host twin of presenter.h GuestOutputImage::ApplyEyeRefresh (submitted = true).
struct N1EyeState {
  bool layout_valid = false, periphery_valid = false;
  // One successful refresh of this mailbox image: e_written = T7 wrote E; out_only = T7 wrote 885 without E;
  // whole = whole-eye frame.
  void Refresh(bool e_written, bool out_only, bool whole, bool damaged = false) {
    if (e_written) {
      layout_valid = true;
      if (damaged) periphery_valid = false;
      else if (whole) periphery_valid = true;
    } else if (out_only) {
      periphery_valid = false;
    }
  }
};

// ==== WX0 (gta4_quest_n1_whole bit 1) ====================
// On a whole-eye frame S0 draws T7 into E AND 885 (the dual write); the screen shows E (N1EndRefresh show_eye, the
// presenter's XR copy reads E), 885's content is not on screen (the XR layer shows the eye window of 885 only on
// S0-refused frames, which write that window themselves). WX0 drops the 885 half once that mailbox image's 885 has had
// one whole write (P885), so a later legacy fallback never shows an UNDEFINED periphery (2790 "885 periphery hole").
// Bit-exact on screen; 885's periphery may then be older than the last whole frame (stale, counted).
inline constexpr uint32_t kN1WholeWx0 = 1u;    // skip T7 -> 885 on whole-eye frames after P885
inline constexpr uint32_t kN1WholeBuilt = 1u;  // bit 2 (WX1: TAIL on whole frames) / 4 are not built: dropped
// P885 per mailbox image (presenter.h GuestOutputImage::out_periphery_valid_ / out_periphery_stale_; the host twin of
// VulkanPresenter::GuestOutputImage::ApplyEyeRefresh's 885 part). valid: 885 had a whole write (T7 on a whole-eye
// frame, a PUBLISHED refresh: the image is then never acquired from UNDEFINED again - ever_successfully_refreshed);
// cleared only by the image's (re)creation (a new object). stale: a whole-eye frame skipped 885 since its last whole
// write (diagnostic: 885's periphery is older than the last whole frame).
// age: whole-eye frames of this image that skipped 885 since its last whole write - the age bound below keeps 885's
// periphery within gta4_quest_n1_whole_age_max whole-eye frames of this image (a layer rect that grows while an
// S0-refused frame is in flight - theater flip, margin change - shows that periphery for 1-3 frames). wholes: whole-eye
// frames of this image (written or skipped) - the per-image every-N counter (a global counter with N a multiple of the
// 3 mailbox images always hit the same image).
struct N1OutState {
  bool valid = false, stale = false;
  uint32_t age = 0, wholes = 0;
  // out_whole: T7 wrote 885 on a whole-eye frame of a published refresh; skipped: a whole-eye frame skipped 885 (WX0).
  void Refresh(bool out_whole, bool skipped) {
#if N1_WX0_MUTANT == 2
    if (skipped) valid = true;  // (mutant: a skip counted as a whole write)
#endif
    if (out_whole || skipped) ++wholes;
    if (out_whole) {
      valid = true;
      stale = false;
      age = 0;
    } else if (skipped) {
      stale = true;
#if N1_WX0_MUTANT != 3
      ++age;  // (mutant 3: the age never grows - the bound never fires)
#endif
    }
  }
};
// Why a frame keeps (or drops) S0's 885 half. kDwSkip = WX0 drops it.
enum N1DualWhy : uint8_t {
  kDwSkip = 0,    // whole-eye, WX0, P885 set, young, no window change, not an every-N frame: E only
  kDwWindowed,    // not a whole-eye frame: no dual write today either
  kDwOff,         // whole-eye, WX0 not latched: today's dual write
  kDwP885,        // whole-eye, WX0, this image's 885 never had a whole write: dual (sets P885)
  kDwEvery,       // whole-eye, WX0, every-th whole frame of this image (gta4_quest_n1_whole_885_every): dual
  kDwWindow,      // whole-eye, WX0, the eye windows changed / theater (whole after whole) / not a CONFIRMED whole
                  // frame (window bits & 3 != 2: no recorder, serial 0): dual
  kDwAge,         // whole-eye, WX0, this image skipped 885 age_max times since its last whole write: dual
  kDwCount
};
// The window bits (quest_stereo::NdEyeWindowFrame = nd_r3_plan_logic.h NdR3WindowFrameBits) that force the dual write:
// 4 the previous frame was whole too (the theater's full frames, quest_theater::g_full_frames: every frame whole) or
// unknown, 8 the windows differ from the previous frame's (margin / prop change), 16 the previous frame's had changed.
// A skip also needs a CONFIRMED whole frame: bits & 3 == 2 (bit 2 whole, bit 1 clear). NdEyeWindowFrame returns 0
// without an active recorder; the caller passes 0 when the window serial is 0 (`!(bits & 1)` alone would let 0
// through).
inline constexpr uint32_t kN1WxWindowForce = 4u | 8u | 16u;
inline constexpr uint32_t kN1WxWholeConfirmed = 2u;
struct N1OutView {
  bool valid = false;
  uint32_t age = 0, wholes = 0;  // (N1OutState at the frame start)
};
// win_bits: this frame's window bits; every 0 = no every-N redraw; age_max 0 = no age bound.
inline N1DualWhy N1DualWrite(bool whole, bool wx0, const N1OutView& out, uint32_t win_bits, uint32_t every,
                             uint32_t age_max) {
  if (!whole) return kDwWindowed;
  if (!wx0) return kDwOff;
#if N1_WX0_MUTANT != 1
  if (!out.valid) return kDwP885;
#endif
#if N1_WX0_MUTANT != 4
  if (win_bits & kN1WxWindowForce) return kDwWindow;
#endif
#if N1_WX0_MUTANT != 7
  if ((win_bits & 3u) != kN1WxWholeConfirmed) return kDwWindow;
#endif
#if N1_WX0_MUTANT != 5
  if (age_max && out.age >= age_max) return kDwAge;
#endif
  if (every && (uint64_t(out.wholes) + 1u) % every == 0) return kDwEvery;
  return kDwSkip;
}
// stale_shown: a published refresh shows 885 (not E) while 885's periphery was stale at the frame start (a WX0 skip
// since its last whole write) and this frame's own T7 did not rewrite 885 WHOLE - the case a layer rect grown in
// flight (theater flip, pose loss, margin change) can expose. Two
// classes: kSsNoWrite - no T7 write of 885 at all (the legacy fallback's scene LOAD publication, a TAIL / S0 refusal
// without T7); kSsWindowed (B-3, not counted before) - a windowed frame whose S0 was refused (ceiling, trip, output
// mode, periphery_init after an out_only, ...): T7 wrote 885 itself but only inside the eye windows (the stereo tape's
// clamp), so 885's periphery stays the stale one. A whole-eye frame whose T7 wrote 885 refreshes the whole image: not
// counted. whole = n1_frame_.whole (false when N1PlanPresent did not run: such a write counts as windowed -
// conservative; WX0 needs S0 latched, so an image is stale there only from an earlier WX0 stretch).
enum N1StaleKind : uint8_t { kSsNone = 0, kSsNoWrite, kSsWindowed };
inline N1StaleKind N1StaleShownKind(bool out_stale, bool published, bool show_eye, bool out_written, bool whole) {
  if (!out_stale || !published || show_eye) return kSsNone;
  if (!out_written) return kSsNoWrite;
#if N1_WX0_MUTANT == 6
  (void)whole;
  return kSsWindowed;  // (mutant 6: counts whole-eye frames whose own T7 rewrote 885 whole)
#elif N1_WX0_MUTANT == 10
  (void)whole;
  return kSsNone;  // (mutant 10: the pre - any own T7 write of 885 counted as fresh, windowed ones too)
#else
  return whole ? kSsNone : kSsWindowed;
#endif
}
inline bool N1StaleShown(bool out_stale, bool published, bool show_eye, bool out_written, bool whole) {
  return N1StaleShownKind(out_stale, published, show_eye, out_written, whole) != kSsNone;
}
// The latch of gta4_quest_n1_whole: WX0 needs S0 latched (bit 1 of the n1 bits); unbuilt bits dropped.
inline uint32_t N1WholeLatch(uint32_t cvar, uint32_t n1_bits) {
  if (!(n1_bits & kN1S0)) return 0u;
  return cvar & kN1WholeBuilt;
}
// (WX0 x O-S0; device bisect logs/gpu7/: O-S0 FAILs ~80 % of its samples with WX0 on, max |d| 255, and PASSes exactly
// with gta4_quest_n1_whole 0 on the same APKs.) An O-S0 sample compares the WHOLE ring image (E, copied whole on a
// sample frame: N1XrwFullCopy) with the WHOLE 885 (quest_xr.cpp RecordN1Check), but a windowed frame's T7 writes only
// the eye windows of E and of 885: the stereo tape clamps every eye scope's render area to the window (stereo_tape.cpp
// "earlier: eye windows", ClampRect / SetScissorsClamped). Outside the windows both images hold their last WHOLE
// write. Before WX0 that was the same whole-eye frame for both (the dual write); with WX0 885's last whole write is
// older than E's whenever this image skipped 885 since (N1OutState::stale) - the compare then sees 885's old periphery
// against E's current one: a difference by design (the screen shows E), not a defect of the window path. A due sample
// is therefore taken only on a frame whose dual write leaves E and 885 equal over the whole compared image: a
// whole-eye frame (T7 writes the whole image into both) or a frame of an image whose 885 periphery is not stale;
// otherwise it waits (pending) for the next such frame. Without WX0 no image is ever
// stale: the cadence is today's exactly (N1SampleTake(g, due, true) == due).
inline constexpr bool N1Os0Comparable(bool whole_eye, bool out_stale) {
#if N1_WX0_MUTANT == 8
  (void)whole_eye;
  (void)out_stale;
  return true;  // (mutant 8: today's cadence under WX0 - the stale periphery is compared)
#else
  return whole_eye || !out_stale;
#endif
}
struct N1SampleGate {
  bool pending = false;  // a due sample waits for a comparable frame
};
// due: the cadence says "sample now" (every n-th S0 present, or every n-th TAIL plan under TAIL); comparable:
// N1Os0Comparable of this frame. held: a due sample that has to wait (counted once); merged: a due sample folded into
// one already waiting (the cadence's denominator: due = taken + held-then-taken + merged + still pending).
// Returns true when this frame carries the sample.
inline bool N1SampleTake(N1SampleGate& g, bool due, bool comparable, uint64_t* held = nullptr,
                         uint64_t* merged = nullptr) {
#if N1_WX0_MUTANT == 9
  (void)g;
  (void)held;
  (void)merged;
  return due && comparable;  // (mutant 9: a held sample is dropped, not taken later)
#else
  if (due) {
    if (g.pending) {
      if (merged) ++*merged;
    } else if (!comparable) {
      if (held) ++*held;
    }
    g.pending = true;
  }
  if (!g.pending || !comparable) return false;
  g.pending = false;
  return true;
#endif
}

// ==== TAIL (bit 2) ===========================
// T4 (the final composite), TAA LITE and the HUD draw into E (RGBA8) instead of 813 (RGBA16F); T7 is not recorded.
// The redirect is at the ATTACHMENT level (deviation 1): the rendering target keeps 813 as its surface (every placement
// / claim / materialization / layout bookkeeping stays on 813), only the colour-0 view and format of a target whose
// colour 0 is 813 become E's; E's own layout is tracked by a shell surface (N1State::shell) that TAA LITE and the
// frontbuffer resolve read through.

// The frame's TAIL state (n1_frame_.tail): planned at the frame start, armed at T4's loop top, then the final
// frontbuffer resolve was taken by A11 with the shell (kTsA11) or recorded from the shell (kTsLate: A11 refused it
// although the plan predicted it would take). Armed and later: the frame shows E (T7 is not recorded).
enum N1TailState : uint8_t { kTsOff = 0, kTsPlanned, kTsArmed, kTsA11, kTsLate, kTsCount };
inline constexpr bool N1TailShowsE(uint8_t state) { return state >= kTsArmed && state < kTsCount; }

// Record-time refusals at the arm point (T4's loop top). Nothing has been drawn into E yet, so the legacy tail runs
// exactly as today (counted late_refuse[..]).
enum N1ArmRefuse : uint8_t {
  kArOk = 0,
  kArMerged,   // the loop never reached T4's top on its own (T4 merged into an earlier DrawPrimitiveUp batch, or an
               // early continue skipped it): counted at the present as "unreached"
  kArSrc,      // T4's colour 0 is no single-sample RGBA16F colour surface (813) with a view
  kArExtent,   // 813's extent differs from E's (the guest output extent)
  kArNoView,   // E or its view is missing
  kArT4Target, // T4's own target did not resolve, or its colour 0 was not 813: disarmed before anything reached E
  // a deferred clear scope with a load-op clear of 813 is open at T4's arm point: under TAIL it would be begun on 813
  // as its own full-extent RGBA16F pass (never carried into T4's scope on E) and its clear would never reach E -
  // refused before anything reached E
  kArPendingClear,
  // NOT a refusal: the frame was armed and T4's target redirected, but T4's draw was never recorded (a
  // placement-materialization failure, a draw-drop hook, a debug skip). E would show a stale window under a fresh HUD:
  // the publication is refused (the previous one stays on screen), E's periphery is marked damaged; a defect the
  // validator FAILs on
  kArT4Skipped,
  kArCount
};
inline constexpr const char* kN1ArmRefuseNames[kArCount] = {"ok",      "unreached",     "src",       "extent",
                                                            "no_view", "t4_target",     "pending_clear",
                                                            "t4_skipped"};
struct N1ArmIn {
  bool merged = false, src_ok = false, extent_ok = false, view_ok = false;
  bool pending_clear_813 = false;  // an open deferred clear scope clears 813 (colour) at the arm point
};
inline N1ArmRefuse N1TailArmCheck(const N1ArmIn& a) {
  if (a.merged) return kArMerged;
  if (!a.view_ok) return kArNoView;
  if (!a.src_ok) return kArSrc;
  if (!a.extent_ok) return kArExtent;
  if (a.pending_clear_813) return kArPendingClear;
  return kArOk;
}

// T4 must overwrite its destination: no blending and all four channels written (the HUD's 0B0A / 010A blends read the
// destination alpha). Otherwise T4 would read E's previous picture where today it reads the scene in 813: refused
// t4_shared_scope (the plan's reason for "T4 does not own its scope").
inline constexpr bool N1T4Overwrites(bool blend_enable, uint32_t rt0_write_mask) {
  return !blend_enable && (rt0_write_mask & 0xFu) == 0xFu;
}

// T4 must also COVER its destination: E is loaded (LOAD from its last picture), so a pixel T4 does not write would show
// the picture of the last frame that refreshed this mailbox image where today it shows this frame's pre-T4 813. Sourced
// from T4's guest state (logical units of 813: the guest viewport x / y / w / h and the PA_SC_WINDOW_SCISSOR rect l / t
// / r / b the record path replays, both must contain the whole target - which contains the eye window), no depth test
// (other than ALWAYS) / stencil test while a depth target is bound, no alpha test (other than ALWAYS), no
// alpha-to-mask. Compare functions are Xenos' (7 = ALWAYS). Not sourced: shader kill in T4's pixel shader (the three
// composite shaders NdTaaCompositePs names; TAA LITE relies on the same identity) and the geometry of T4's draw (a
// full-screen quad by the composite's construction).
struct N1T4CoverIn {
  float vp_x = 0.0f, vp_y = 0.0f, vp_w = 0.0f, vp_h = 0.0f;
  int32_t sc_l = 0, sc_t = 0, sc_r = 0, sc_b = 0;
  uint32_t width = 0, height = 0;  // 813's logical extent
  bool depth_bound = false, depth_enable = false, stencil_enable = false, two_sided = false;
  uint32_t depth_function = 7, stencil_function = 7, ccw_stencil_function = 7;
  bool alpha_test = false, alpha_to_mask = false;
  uint32_t alpha_function = 7;
};
inline bool N1T4Covers(const N1T4CoverIn& c) {
  if (!c.width || !c.height) return false;
  const float x0 = c.vp_w >= 0.0f ? c.vp_x : c.vp_x + c.vp_w, x1 = c.vp_w >= 0.0f ? c.vp_x + c.vp_w : c.vp_x;
  const float y0 = c.vp_h >= 0.0f ? c.vp_y : c.vp_y + c.vp_h, y1 = c.vp_h >= 0.0f ? c.vp_y + c.vp_h : c.vp_y;
  if (!(x0 <= 0.0f && y0 <= 0.0f && x1 >= float(c.width) && y1 >= float(c.height))) return false;  // (NaN: false)
  if (c.sc_l > 0 || c.sc_t > 0 || c.sc_r < int32_t(c.width) || c.sc_b < int32_t(c.height)) return false;
  if (c.depth_bound) {
    if (c.depth_enable && c.depth_function != 7u) return false;
    if (c.stencil_enable &&
        (c.stencil_function != 7u || (c.two_sided && c.ccw_stencil_function != 7u)))
      return false;
  }
  if (c.alpha_test && c.alpha_function != 7u) return false;
  if (c.alpha_to_mask) return false;
  return true;
}

// The attachment-level redirect (N1TailRedirect, after QuestResolveRenderingTarget, never inside it: the target memo
// returns targets without resolving them and must never store a redirected one). The first call after the arm is T4's
// own target: a mismatch there disarms (nothing reached E yet: arm[t4_target]); after it, only a target whose colour 0
// is 813 is redirected (the HUD), anything else is left alone. Host-tested with a memo stub (n1_tests TestTailPieces).
enum N1RedirectAct : uint8_t { kRdNone = 0, kRdRedirect, kRdDisarm };
inline N1RedirectAct N1RedirectDecide(bool armed, uint32_t redirects_so_far, bool resolved, bool colour0_is_813) {
  if (!armed) return kRdNone;
  const bool match = resolved && colour0_is_813;
  if (!redirects_so_far && !match) return kRdDisarm;
  return match ? kRdRedirect : kRdNone;
}

// The A11 predictor (plan time; the `a11_predict` reason): A11 takes the frame's frontbuffer resolve when it is the
// last command, resolves the presented generation, is no swap / depth / clearing / exponent / parameter / sub-resource
// resolve, and the frame-level gates of the A11 site hold (graphics_system.cpp "resolve_matches_present &&
// command_index + 1 == current_frame_.size() && ..."). The surface-level checks (owner, layout, extents, written) are
// evaluated by A11 itself; a miss there is the late path (n1 late=).
struct N1A11In {
  bool last_resolve = false, matches_present = false, swap = false, depth = false, clears = false;
  bool exponent = false, params = false, sub = false, partial = false;
  bool hdr_output = false, present_from_surface = true, diag = false, temporal = false, smaa = false, ssaa = false;
  bool cpu_read = false, texture_input = false;
};
inline bool N1A11Predict(const N1A11In& a) {
  return a.last_resolve && a.matches_present && !a.swap && !a.depth && !a.clears && !a.exponent && !a.params &&
         !a.sub && !a.partial && !a.hdr_output && a.present_from_surface && !a.diag && !a.temporal && !a.smaa &&
         !a.ssaa && !a.cpu_read && !a.texture_input;
}

// extra_813 (plan time): a command in (T4, last) that reads or writes 813 other than through colour 0 of a draw /
// clear (redirected to E): a resolve of 813 (its content would be the pre-T4 scene, not the composite), 813 at MRT
// 1..3 (that write would land in 813 while colour 0 lands in E) or as the depth target. `at(i)` returns N1TailCmd.
// Sampled reads: in gta4_native a draw samples texture resources only (NativeTextureResource: resolve destinations and
// uploads - the frame's textures / postfx_half_scene / depth_handoff_source are all such resources), so a sampled read
// of 813 needs a resolve of 813 first. A resolve whose source handle is 813 is this plan reason; one whose source is
// another handle whose EDRAM placement owner is 813 (an alias), and a placement materialization into or out of 813
// after T4, are not visible at plan time: counted at record time (x813=, a validator defect).
// presenter: a draw in (T4, last) with no bound target at all (ResolveRenderingTarget gives it the presenter view,
// uses_presenter): plan-time refusal uses_presenter instead of the after-the-fact presenter= defect.
struct N1TailCmd {
  bool resolve_813 = false;  // a resolve whose source is 813
  bool mrt_813 = false;      // 813 at render target 1..3 or as depth
  bool presenter = false;    // a draw with no bound render target / depth (writes the presenter image, 885)
};
struct N1TailScanOut {
  uint32_t extra = 0, presenter = 0;
};
template <typename At>
inline N1TailScanOut N1TailScan(size_t n, size_t comp, At at) {
  N1TailScanOut o;
  if (comp >= n) return o;
  for (size_t i = comp + 1; i + 1 < n; ++i) {  // (the last command is the final resolve: a11_predict checks it)
    const N1TailCmd c = at(i);
    if (c.resolve_813 || c.mrt_813) ++o.extra;
    if (c.presenter) ++o.presenter;
  }
  return o;
}
template <typename At>
inline uint32_t N1TailExtra813(size_t n, size_t comp, At at) {
  return N1TailScan(n, comp, at).extra;
}

// The A11 debt ("Debt"; K1: on 99.6 % of the census frames A11 deferred the final resolve - the main path): the next
// frame pays the deferred frontbuffer resolve at its start. After a TAIL frame its source is that frame's E (sampled
// in SHADER_READ_ONLY, never transitioned: the presenter may be copying it) - not 813, which holds the pre-T4 scene.
// The record is valid while the presenter's eye-companion epoch is unchanged (no E was destroyed since: a release or a
// resize would leave the handle dangling) and the frame queue is the XR queue (two_queue refuses TAIL).
struct N1DebtRec {
  bool valid = false;
  uint64_t epoch = 0;   // VulkanPresenter::EyeCompanionEpoch() at record time
  uint64_t image = 0;   // E (identity, for the log)
  uint32_t width = 0, height = 0;
};
enum N1DebtAct : uint8_t { kDaLegacy = 0, kDaFromE, kDaLost, kDaCount };
inline constexpr const char* kN1DebtActNames[kDaCount] = {"legacy", "from_e", "lost"};
// paid_now: the frame pays the deferred resolve (it does not resolve the generation again).
inline N1DebtAct N1DebtDecide(bool paid_now, const N1DebtRec& rec, uint64_t epoch_now, bool two_queue) {
  if (!paid_now || !rec.valid) return kDaLegacy;
  if (rec.epoch != epoch_now || two_queue || !rec.image || !rec.width || !rec.height) return kDaLost;
  return kDaFromE;
}

// The refresh outcome of a TAIL frame (presenter.h EyeRefresh inputs). An armed frame wrote E's window (T4 / TAA /
// HUD); when it reached the present it shows E (unless a judge refused the publication: then nothing is published,
// E's window holds a picture no publication names - harmless, the next refresh of this image rewrites it). An armed
// frame that never reached the present (the record loop failed after the arm) left a partial window: E's periphery is
// marked damaged so S0 / TAIL wait for the next whole-eye frame.
struct N1TailRefreshOut {
  bool e_written = false, show_eye = false, e_damaged = false;
};
// t4_skipped (arm[t4_skipped]): T4's draw was never recorded after its target was redirected - the publication is
// refused by the present site (published = false) and E is marked damaged (conservative: the HUD may have drawn
// over a stale window; the periphery waits for the next whole-eye frame).
inline N1TailRefreshOut N1TailRefresh(uint8_t state, bool presented, bool published, bool t4_skipped = false) {
  N1TailRefreshOut o;
  if (!N1TailShowsE(state)) return o;
  o.e_written = true;
  o.show_eye = presented && published && !t4_skipped;
  o.e_damaged = !presented || t4_skipped;
  return o;
}

// The tag of a refresh the presenter hands to the XR copy (presenter.h EyeRefresh::tag, quest_xr N1GuestCopy::tag;
// written next to an xr_capture as xr_capture_N.txt "n1_tag="): proves which class of frame a capture shows
// (n1_tailcap.sh / n1_capdiff.py: an "on" capture that is not a TAIL frame is NOT_ENGAGED, never SAME). bit 0 (set by
// the presenter): the publication shows E; bit 1: a TAIL frame (T4 / TAA / HUD drew into E); bit 2: a whole-eye
// frame.
enum : uint8_t { kN1TagShowE = 1u, kN1TagTail = 2u, kN1TagWhole = 4u };
inline constexpr uint8_t N1RefreshTag(bool tail_shown, bool whole) {
  return uint8_t((tail_shown ? kN1TagTail : 0u) | (whole ? kN1TagWhole : 0u));
}

// ---- F2's census sources (F2 itself not built; its dry run no longer an upper bound in t1_exp / t1_shape) ---
// T1 = the last resolve of 813 before T4 (813 -> 823). F2 hard-codes T1's x2 (exponent 1) and its fp16 sanitize, and
// samples 813 1:1 in place of 823: refused t1_exp when the exponent is not 1, t1_shape when T1 is not a full-rect 1:1
// level-0 resolve into an RGBA16F texture (kFlagXenosFloat16Pack = the destination is RGBA16F, graphics_system.cpp
// RecordResolveConversion) of 813's extent. found = false (no T1 before T4): t1_shape.
struct N1T1In {
  bool found = false;
  int32_t exponent = 0;
  bool full_rect = false, point0 = false, level0 = false, f16_dest = false, same_extent = false, swap = false;
};
inline NdN1Reason N1T1Reason(const N1T1In& t) {
  if (!t.found) return kRsT1Shape;
  if (t.exponent != 1) return kRsT1Exp;
  if (!t.full_rect || !t.point0 || !t.level0 || !t.f16_dest || !t.same_extent) return kRsT1Shape;
  return kRsOk;
}
// The order-aware lazy-823 counter (K1: the census counter ignored order): draws after T1 that sample 823 other than T4
// itself. 0 = T1 can be elided lazily under F2 ("T1 lazy elision"; the previous-frame readers before S2 are a separate,
// still unsourced condition). reads(i) = command i is a draw sampling 823.
template <typename Reads>
inline uint32_t N1Lazy823After(size_t n, size_t t1, size_t comp, Reads reads) {
  uint32_t c = 0;
  if (t1 >= n) return 0;
  for (size_t i = t1 + 1; i < n; ++i)
    if (i != comp && reads(i)) ++c;
  return c;
}

// ==== F2 (bit 4) ===================================================
// T4 samples the HDR scene in 813 directly through HdrTap (T1's x2 and fp16 sanitize applied after the filter, the tap
// coordinate clamped to the eye window) and T1 (813 -> 823) is LAZY: its command is not recorded where it stands; at
// T4's arm point it is dropped when F2 goes live (TAIL armed) and recorded there otherwise (exact: nothing writes 813
// between T1 and T4 and nothing reads or writes 823 after T1 but T4 - the walk plan proves both). HdrTap is a SPIR-V
// rewrite of T4's own module (quest/deferred/nd_fog_logic.h NdFogFoldConvert with the PSB locator: the fog fold's
// five ops after every sample of the HDR stage, the F1-edge window clamp at push byte 48); T4's 813 binding is a second
// descriptor assignment of the walk (the HDR stage's view = 813's view at T4 after the planned swaps), chosen at
// record time.
inline constexpr uint8_t kN1F2Variant = 0x6Au;     // GetOrCreatePipeline key.nd_light_variant: fold + window clamp
inline constexpr uint8_t kN1F2VariantCtl = 0x6Bu;  // O-F2 control c1: the clamp with exponent 0 (T4 at x1)
inline constexpr bool N1F2IsVariant(uint8_t v) { return v == kN1F2Variant || v == kN1F2VariantCtl; }

// The walk plan's facts (PrepareFrameTextures, before the walk). T1 = the last resolve before T4 whose source is T4's
// colour 0 (813) and whose destination is the texture T4 samples at `stage`.
struct N1F2WalkIn {
  bool composite = false;   // T4 found (the frame's final composite, not temporal), with a pipeline state
  N1T1In t1;                // T1's shape (found / exponent / rect / point / level / RGBA16F destination / extent)
  bool t1_clears = false;   // T1 also clears (colour or depth): a late T1 would clear 813 after T2 / T3 read it
  bool view_ok = false;     // 823's image: 2D, 1 mip, single sample, identity swizzle, RGBA16F, 813's extent
  bool surface_ok = false;  // 813: a single-sample RGBA16F colour surface with a view, of T4's target extent
  uint32_t lazy823 = 0;     // commands after T1 other than T4 sampling 823, or resolving into it
  uint32_t write813 = 0;    // commands in (T1, T4) writing 813 / its EDRAM (draw / clear targets, resolve clears)
  // the previous frame's readers of 823: draws sampling it before this frame's first resolve into it
  // (S2) - they would read the raw window a lazy T1 left; a CPU readback of 823 (a locked texture)
  uint32_t prev823 = 0;
  bool cpu823 = false;
  bool module_ok = false;   // T4's pixel shader: HdrTap proven at the stage for every registered source (Android)
  bool paged = false;       // the paged indexed descriptor backend (the second assignment)
  // T4's sampler at the HDR stage: min == mag, no anisotropy, no border clamp (the window clamp keeps the quad's LOD
  // and footprint only then)
  bool filter_ok = false;
};
inline NdN1Reason N1F2WalkReason(const N1F2WalkIn& in) {
  if (!in.composite) return kRsNoComposite;
  const NdN1Reason t1 = N1T1Reason(in.t1);
  if (t1 != kRsOk) return t1;
  if (in.t1_clears || !in.view_ok || !in.surface_ok) return kRsT1Shape;
  if (in.lazy823 || in.write813 || in.prev823 || in.cpu823) return kRsF2Lazy;
  if (!in.paged || !in.module_ok || !in.filter_ok) return kRsF2Module;
  return kRsOk;
}

// ---- F2-K (gta4_quest_n1_f2_key): a write in (T1, T4) to a surface that
// matches 813 by EDRAM address only. Today's rule (key rule off) refuses every such write (lazy part w813a / c813).
// With the key rule a write whose guest placement key (surface_view.h GetGuestPlacementKey: base tiles, pitch, sample
// extent, depth) is DECODED on both sides and DIFFERS from 813's is FOREIGN: it goes to another NativeSurfaceImage
// (images are found by handle, GS GetOrCreateSurfaceImage) and a materialization between the two needs equal keys
// (RecordSurfaceMaterialization), so 813's VkImage is untouched. A write whose key EQUALS 813's (any address, any
// handle) is refused with the key rule even when the address differs (it may become the placement owner of 813's
// key). Undecodable keys keep the old refusal.
struct N1F2SurfKey {
  bool ok = false;  // DecodeGuestSurfaceView succeeded
  uint32_t base = 0, pitch = 0, width = 0, height = 0;
  bool depth = false;
  bool Same(const N1F2SurfKey& o) const {
#if M56_MUTANT == 3
    return ok && o.ok && base == o.base && width == o.width && height == o.height && depth == o.depth;
#else
    return ok && o.ok && base == o.base && pitch == o.pitch && width == o.width && height == o.height &&
           depth == o.depth;
#endif
  }
};
enum N1F2W813Kind : uint8_t {
  kW813None = 0,  // no match: not a write of 813
  kW813Handle,    // 813's own handle (refused: lazy w813h)
  kW813Address,   // EDRAM address only / an equal key (refused: lazy w813a, c813)
  kW813Foreign,   // key rule: address equal, both keys decoded, keys differ (NOT a write of 813: counted w813k)
  kW813KindCount
};
inline constexpr const char* kN1F2W813KindNames[kW813KindCount] = {"none", "handle", "address", "foreign"};
// handle / address: the written surface's descriptor; h813 / a813 / k813: 813's (T4's colour 0). key_rule:
// gta4_quest_n1_f2_key latched for the frame. With key_rule false this is exactly today's same813 (n1_f2.inc).
inline uint8_t N1F2Write813Kind(uint32_t handle, uint32_t address, const N1F2SurfKey& key, uint32_t h813,
                                uint32_t a813, const N1F2SurfKey& k813, bool key_rule) {
  if (!handle) return kW813None;
  if (handle == h813) return kW813Handle;
  const bool addr = a813 && address == a813;
  if (!key_rule) return addr ? uint8_t(kW813Address) : uint8_t(kW813None);
#if M56_MUTANT != 1
  if (key.Same(k813)) return kW813Address;  // (an equal key: a materialization source / owner of 813's key)
#endif
  if (!addr) return kW813None;
#if M56_MUTANT == 2
  return kW813Foreign;
#endif
  if (key.ok && k813.ok) return kW813Foreign;
  return kW813Address;  // (a key that does not decode: today's refusal)
}
// F2-K's record-time guard (every F2 frame with the key rule): 813's colour writer serial, VkImage and view noted when
// T1 is deferred must be unchanged at T4's arm, and the view must be the one the walk bound for HdrTap. A claim,
// a materialization or a handoff into 813 changes the serial; a resolve swap of 813 changes the image (and view).
// Returns the mismatch bits (1 serial, 2 image, 4 view, 8 the walk's view); 0 = unchanged.
inline uint32_t N1F2KeyGuard(uint64_t serial_t1, uint64_t serial_t4, uint64_t image_t1, uint64_t image_t4,
                             uint64_t view_t1, uint64_t view_t4, uint64_t view_walk) {
  uint32_t m = 0;
  if (serial_t1 != serial_t4) m |= 1u;
#if M56_MUTANT != 4
  if (image_t1 != image_t4) m |= 2u;
#endif
  if (view_t1 != view_t4) m |= 4u;
#if M56_MUTANT != 5
  if (view_walk != view_t4) m |= 8u;
#endif
  return m;
}
// The guard is a detector, not a refusal: at T4's arm 813 has already changed and the late T1 copies the changed 813
// (not the picture of a frame without F2). The first mismatch latches the key rule OFF for the process (back to the
// address rule until a restart; logged once) and run_validate FAILs a run with guard / late > 0.
inline bool N1F2KeyLatch(bool latched, uint32_t guard_mismatch) {
#if M56_MUTANT == 19
  (void)guard_mismatch;
  return latched;
#else
  return latched || guard_mismatch != 0;
#endif
}
inline bool N1F2KeyRuleOn(uint32_t cvar, bool latched) { return cvar != 0 && !latched; }
// O-F2 for F2-K: O-F2's B replays T4 legacy on 823 written by the LATE T1 (at the arm), so with the key rule a forgiven
// write that did change 813 shows in A and B alike - O-F2 was blind to F2-K's only failure. On a key-rule frame O-F2
// will sample, T1 is therefore recorded at its OWN place (not deferred): B then reads the no-F2 823 and A (HdrTap) 813
// at T4 - equal only if nothing between T1 and T4 changed 813's eye window. Taken when the next live frame is an O-F2
// sample (live_next % n == 0, as N1F2SampleKind) or the walk forgave a foreign-key write this frame (those frames are
// what F2-K adds; one sample in flight - a busy oracle skips them, counted skips=). A frame that does not go live after
// all keeps T1 in place: T4 legacy, the exact picture.
inline bool N1F2KeyInPlace(bool key_rule, bool oracle, uint32_t n, uint64_t live_next, bool foreign) {
#if M56_MUTANT == 18
  return false;
#endif
  return key_rule && oracle && n && (foreign || live_next % n == 0);
}
// The O-F2 sample kind of an in-place frame that went live: 1 the oracle; with bit 32 the controls in turn - 2 c1 (the
// exponent-0 module), 3 c2 (the shifted compare), 4 c3 (813's colour cleared at T4's arm: a write between T1 and T4
// that the in-place oracle must see).
inline uint8_t N1F2InPlaceSampleKind(bool neg, uint32_t& ctl_next) {
  if (!neg) return 1;
  const uint8_t k = uint8_t(2 + ctl_next % 3);
  ++ctl_next;
  return k;
}

// The frame's F2 state (n1_frame_.f2): planned (the TAIL plan took F2), deferred (T1's command reached and not
// recorded), live (T4 armed under TAIL: T4 takes HdrTap + the 813 binding), late (TAIL refused at the arm: T1 recorded
// there, T4 legacy), lost (TAIL disarmed at T4's own target after F2 went live: T1 recorded there, T4 legacy - a
// validator defect).
enum N1F2State : uint8_t { kF2Off = 0, kF2Planned, kF2Deferred, kF2Live, kF2Late, kF2Lost, kF2Count };
inline constexpr const char* kN1F2StateNames[kF2Count] = {"off", "planned", "deferred", "live", "late", "lost"};
struct N1F2Act {
  uint8_t state = kF2Off;
  bool record_t1 = false;  // record the deferred T1 now (outside any scope)
};
// At T4's arm point (after N1TailArm). oracle_sample: an O-F2 sample frame (T1 recorded for the legacy replay, F2 live).
inline N1F2Act N1F2AtArm(uint8_t state, bool tail_armed, bool oracle_sample) {
  if (state != kF2Deferred) return {state == kF2Planned ? uint8_t(kF2Off) : state, false};  // (T1 never reached)
  if (tail_armed) return {kF2Live, oracle_sample};
  return {kF2Late, true};
}
// TAIL disarmed at T4's own target (N1RedirectDecide kRdDisarm) after the arm. t1_recorded: the oracle sample's late T1.
inline N1F2Act N1F2OnDisarm(uint8_t state, bool t1_recorded) {
  if (state != kF2Live) return {state, false};
  return {kF2Lost, !t1_recorded};
}

// ---- O-F2 (bit 16 with 4): T4 replayed twice into scratch RGBA8 eye images on a sample frame - A = F2 (the HdrTap
// module, the 813 binding), B = legacy (T4's own module, 823 after the late T1) - and compared per eye inside the eye
// window: the interior (the window narrowed by kN1F2Inset on the clamped sides) must be EXACT; the band (the window's
// edge texels and their neighbours) is counted and must stay <= 1 code. The controls (bit 32) replace A: c1 = the
// exponent-0 module (T4 at x1: seen through the interior - the GPU path's control), c2 = A compared one column
// shifted inside the interior (a CPU-side control of the comparison's sensitivity only: seen unless the interior has
// no 1-px gradient > 1 code: vacuous). kN1F2Inset is an assumption (Exactness): T4's HDR taps reach at most 4 texels
// from the pixel's own (the fold refuses Offset operands; constant-driven offsets are not derived).
inline constexpr uint32_t kN1F2Inset = 4;
struct N1F2Rect {
  uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
};
// The window narrowed by `inset` on every side that is not the image border (an axis < 2 texels: not narrowed).
inline N1F2Rect N1F2Interior(N1F2Rect window, uint32_t width, uint32_t height, uint32_t inset = kN1F2Inset) {
  N1F2Rect r = window;
  r.x1 = std::min(r.x1, width);
  r.y1 = std::min(r.y1, height);
  if (r.Empty()) return r;
  const auto narrow = [&](uint32_t a0, uint32_t a1, uint32_t size, uint32_t& n0, uint32_t& n1) {
    if (a1 < a0 + 2) return;
    if (a0 > 0) n0 = a0 + inset;
    if (a1 < size) n1 = a1 > inset ? a1 - inset : 0;
    if (n1 < n0) n1 = n0;
  };
  const N1F2Rect c = r;
  narrow(c.x0, c.x1, width, r.x0, r.x1);
  narrow(c.y0, c.y1, height, r.y0, r.y1);
  return r;
}
struct N1F2Cmp {
  N1DiffStats interior, band;  // test vs reference, RGBA8 channels
  uint32_t ref_max = 0;        // the reference's largest colour code in the interior (c1's vacuity)
  uint32_t shift_max = 0;      // the reference's largest 1-px horizontal step inside the interior (c2's vacuity)
  // the smallest distance (texels) of a differing interior pixel to the nearest CLAMPED side of the window
  // (UINT32_MAX: none, or no clamped side): small values point at a tap reaching further than kN1F2Inset (the inset
  // assumption), large ones at the tap's arithmetic (or an fp16 special in the footprint)
  uint32_t idist = UINT32_MAX;
  // (f2fix) the band's channels > 1 code and the largest difference by the clamped side the pixel lies within
  // kN1F2Inset texels of (0 lo x, 1 hi x, 2 lo y, 3 hi y; a corner pixel counts for both sides): shows WHICH side
  // fails (the left-eye band failure: hi x, the fog's 1/256 hi inset)
  std::array<uint32_t, 4> side_dgt1{}, side_max{};
};
inline constexpr const char* kN1F2SideNames[4] = {"lo_x", "hi_x", "lo_y", "hi_y"};
// test / ref: w x h RGBA8 rows. shift (c2): only the interior is compared, the test pixel (x - shift, y) with
// x - shift inside the interior too (a right-eye window's first column must not meet a pixel outside the window,
// which the stereo tape leaves uncleared).
inline N1F2Cmp N1F2Compare(const uint8_t* test, const uint8_t* ref, uint32_t w, uint32_t h, N1F2Rect window,
                           uint32_t shift = 0) {
  N1F2Cmp c;
  window.x1 = std::min(window.x1, w);
  window.y1 = std::min(window.y1, h);
  if (window.Empty()) return c;
  const N1F2Rect in = N1F2Interior(window, w, h);
  for (uint32_t y = window.y0; y < window.y1; ++y)
    for (uint32_t x = window.x0; x < window.x1; ++x) {
      const bool interior = x >= in.x0 && x < in.x1 && y >= in.y0 && y < in.y1;
      const uint8_t* r = ref + (size_t(y) * w + x) * 4;
      if (interior && x > in.x0)
        for (uint32_t k = 0; k < 3; ++k)
          c.shift_max = std::max(c.shift_max, uint32_t(std::abs(int(r[k]) - int((r - 4)[k]))));
      if (shift && (!interior || x < in.x0 + shift)) continue;
      const uint8_t* t = test + (size_t(y) * w + (x - shift)) * 4;
      N1DiffStats& s = interior ? c.interior : c.band;
      for (uint32_t k = 0; k < 4; ++k) {
        ++s.n;
        ++s.band_n[r[k] >> 6];
        if (interior && k < 3) c.ref_max = std::max(c.ref_max, uint32_t(r[k]));
        const uint32_t d = uint32_t(std::abs(int(t[k]) - int(r[k])));
        if (!d) continue;
        if (interior) {
          // (the clamped sides: those N1F2Interior narrowed)
          if (in.x0 > window.x0) c.idist = std::min(c.idist, x - window.x0);
          if (in.x1 < window.x1) c.idist = std::min(c.idist, window.x1 - 1 - x);
          if (in.y0 > window.y0) c.idist = std::min(c.idist, y - window.y0);
          if (in.y1 < window.y1) c.idist = std::min(c.idist, window.y1 - 1 - y);
        }
        if (!interior) {
          const bool near[4] = {in.x0 > window.x0 && x < in.x0, in.x1 < window.x1 && x >= in.x1,
                                in.y0 > window.y0 && y < in.y0, in.y1 < window.y1 && y >= in.y1};
          for (uint32_t side = 0; side < 4; ++side) {
            if (!near[side]) continue;
            if (d > 1) ++c.side_dgt1[side];
            c.side_max[side] = std::max(c.side_max[side], d);
          }
        }
        if (d == 1) {
          ++s.d1;
          ++s.band_d1[r[k] >> 6];
          if (t[k] > r[k]) ++s.up;
        } else {
          ++s.dgt1;
        }
        s.max_d = std::max(s.max_d, d);
      }
    }
  return c;
}
// O-F2 verdict of one eye: VACUOUS without an interior; FAIL on any interior difference or a band difference > 1 code.
inline N1Verdict N1F2Judge(const N1F2Cmp& c) {
  if (!c.interior.n) return kVdVacuous;
  if (c.interior.max_d > 0 || c.band.max_d > 1) return kVdFail;
  return kVdPass;
}
// (F2-K: c3 = 813 written between T1 and T4 on an in-place key frame, sample kind 4: N1F2InPlaceSampleKind)
// (F2-E: c4 = the band T1 of the edge-exact path replaced by a magenta band on a band-checked sample, kind 5)
enum N1F2Control : uint8_t {
  kF2CtlNone = 0,
  kF2CtlExp = 1,
  kF2CtlShift = 2,
  kF2Ctl813 = 3,
  kF2CtlBandT1 = 4,
  // (F2-E under T4 foveation) c5 = replay A begun WITHOUT the rate map (its band passes too) while B takes T4's map:
  // O-F2 must see the coarse periphery (sample kind 6)
  kF2CtlRate = 5,
  // (F2-E form A) c6 = in the MERGED band scope (the band T1 or the band T4 in turn, gta4_quest_n1_f2_band) the last
  // draw is not drawn - its scissor is cleared to magenta inside the scope instead (a stale value would be blind on
  // static content, the c4 lesson): O-F2 must see it in the band, which proves it compares the merged scope's output
  // (sample kind 7)
  kF2CtlMerge = 6,
  kF2CtlCount
};
inline constexpr const char* kN1F2ControlNames[kF2CtlCount] = {"none",      "c1_exp1", "c2_shift", "c3_w813",
                                                               "c4_bandt1", "c5_rate", "c6_merge"};
// The control of an O-F2 sample kind (2 c1, 3 c2, 4 c3, 5 c4, 6 c5, 7 c6; others none).
inline uint8_t N1F2ControlOfKind(uint8_t kind) {
  return kind == 2   ? uint8_t(kF2CtlExp)
         : kind == 3 ? uint8_t(kF2CtlShift)
         : kind == 4 ? uint8_t(kF2Ctl813)
         : kind == 5 ? uint8_t(kF2CtlBandT1)
         : kind == 6 ? uint8_t(kF2CtlRate)
         : kind == 7 ? uint8_t(kF2CtlMerge)
                     : uint8_t(kF2CtlNone);
}
// (F2-E) the strict verdict: the band too must be exact (the same picture; the 1-code band tolerance of N1F2Judge hid
// the right eye's lo_x band on 90 % of the probes). Used on frames of the edge-exact path and with
// gta4_quest_n1_f2_edge bit 2.
inline N1Verdict N1F2JudgeStrict(const N1F2Cmp& c) {
  if (!c.interior.n) return kVdVacuous;
#if M57_MUTANT == 3
  if (c.interior.max_d > 0 || c.band.max_d > 1) return kVdFail;
#else
  if (c.interior.max_d > 0 || c.band.max_d > 0) return kVdFail;
#endif
  return kVdPass;
}
// (GPU7 F2N FAIL record; gta4_quest_n1_f2_rec) the O-F2 sample's differing interior channels located (x, y, channel,
// test / reference codes), the raw 813 texels around one of them, and a census of 813's texels in the compare window
// by fp16 class - the inputs that decide between the host model's M1 (half-precision filtering: a weight x texel
// product in the fp16 denormal range) and M2 (a texel >= 32752 / inf / NaN in the footprint). Pure functions: the
// device calls them on the readback, the host tests force the differences.
struct N1F2Diff {
  uint32_t x = 0, y = 0, ch = 0;
  uint8_t test = 0, ref = 0;
};
// Every differing interior channel (N1F2Interior of the window, as N1F2Compare): the first max_out kept in scan order
// (rows, then columns, then channels); returns how many differ in all.
inline uint64_t N1F2LocateInterior(const uint8_t* test, const uint8_t* ref, uint32_t w, uint32_t h, N1F2Rect window,
                                   N1F2Diff* out, uint32_t max_out) {
  window.x1 = std::min(window.x1, w);
  window.y1 = std::min(window.y1, h);
  if (window.Empty()) return 0;
  const N1F2Rect in = N1F2Interior(window, w, h);
  uint64_t n = 0;
  for (uint32_t y = in.y0; y < in.y1; ++y)
    for (uint32_t x = in.x0; x < in.x1; ++x) {
      const size_t o = (size_t(y) * w + x) * 4;
      for (uint32_t k = 0; k < 4; ++k) {
        if (test[o + k] == ref[o + k]) continue;
        if (n < max_out) out[n] = N1F2Diff{x, y, k, test[o + k], ref[o + k]};
        ++n;
      }
    }
  return n;
}
// fp16 classes of one channel (raw bits): 0 zero, 1 subnormal, 2 dark (normal, |t| < 2^-11: with a bilinear weight
// <= 1/4 the product falls below 2^-13, next to fp16's denormal range), 3 normal, 4 big (|t| >= 32752: x2 meets the
// +-65504 clamp), 5 non-finite (inf / NaN)
enum N1F2TexClass : uint8_t { kTcZero = 0, kTcSub, kTcDark, kTcNormal, kTcBig, kTcNonFinite, kTcCount };
inline constexpr const char* kN1F2TexClassNames[kTcCount] = {"zero", "sub", "dark", "normal", "big", "nonfinite"};
inline N1F2TexClass N1F2HalfClass(uint16_t h) {
  const uint32_t e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
  if (e == 31) return kTcNonFinite;
  if (e == 0) return m ? kTcSub : kTcZero;
  if (e < 4) return kTcDark;                       // 2^(e-15) * 1.m < 2^-11
  if (e == 30 || (e == 29 && m == 0x3FFu)) return kTcBig;  // 32752 = 2^14 * (1 + 1023/1024) .. 65504
  return kTcNormal;
}
struct N1F2TexCensus {
  uint64_t n = 0;                              // channels counted (RGB + A of every texel in the window)
  std::array<uint64_t, kTcCount> cls{};        // by N1F2TexClass
  uint64_t texels_low = 0;  // texels with a colour channel (RGB) zero-excluded subnormal or dark
};
// src: the eye's 813 as raw RGBA16F rows (w813 x h813); window in 813's texels (clamped to the image).
inline N1F2TexCensus N1F2Census813(const uint16_t* src, uint32_t w813, uint32_t h813, N1F2Rect window) {
  N1F2TexCensus c;
  window.x1 = std::min(window.x1, w813);
  window.y1 = std::min(window.y1, h813);
  if (window.Empty()) return c;
  for (uint32_t y = window.y0; y < window.y1; ++y)
    for (uint32_t x = window.x0; x < window.x1; ++x) {
      const uint16_t* t = src + (size_t(y) * w813 + x) * 4;
      bool low = false;
      for (uint32_t k = 0; k < 4; ++k) {
        const N1F2TexClass cl = N1F2HalfClass(t[k]);
        ++c.n;
        ++c.cls[cl];
        if (k < 3 && (cl == kTcSub || cl == kTcDark)) low = true;
      }
      if (low) ++c.texels_low;
    }
  return c;
}
// The size x size patch of raw texels whose top-left is (cx - size / 2 + 1, cy - size / 2 + 1) (size 4: the bilinear
// footprints of the pixel at any 2x2 alignment and of a 4x4 coarse fragment centred on it), clamped to the image edge
// (a clamped read repeats the edge texel, as the sampler's clamp would); out: size * size * 4 halves, row major.
inline void N1F2Patch813(const uint16_t* src, uint32_t w813, uint32_t h813, uint32_t cx, uint32_t cy, uint32_t size,
                         uint16_t* out) {
  for (uint32_t j = 0; j < size; ++j)
    for (uint32_t i = 0; i < size; ++i) {
      const int64_t sx = int64_t(cx) - int64_t(size / 2) + 1 + i, sy = int64_t(cy) - int64_t(size / 2) + 1 + j;
      const uint32_t x = uint32_t(std::clamp<int64_t>(sx, 0, int64_t(w813) - 1));
      const uint32_t y = uint32_t(std::clamp<int64_t>(sy, 0, int64_t(h813) - 1));
      std::memcpy(out + (size_t(j) * size + i) * 4, src + (size_t(y) * w813 + x) * 4, 8);
    }
}
// The pixel (x, y) of the w x h compare image in 813's texels (equal extents: the same; otherwise scaled by the
// texel centres, x813 = floor((x + 0.5) * w813 / w))
inline void N1F2To813(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t w813, uint32_t h813, uint32_t* x813,
                      uint32_t* y813) {
  *x813 = w == w813 ? x : uint32_t(std::min<uint64_t>(w813 - 1, (uint64_t(x) * 2 + 1) * w813 / (uint64_t(w) * 2)));
  *y813 = h == h813 ? y : uint32_t(std::min<uint64_t>(h813 - 1, (uint64_t(y) * 2 + 1) * h813 / (uint64_t(h) * 2)));
}
// One record line's text body (the caller prefixes "n1-of2rec ..."): the patch as hex halves, rows by '/', texels by
// ' ', channels by ','. Example "3c00,0000,0000,3c00 ...".
inline std::string N1F2PatchText(const uint16_t* patch, uint32_t size) {
  std::string s;
  char buf[24];
  for (uint32_t j = 0; j < size; ++j) {
    if (j) s += '/';
    for (uint32_t i = 0; i < size; ++i) {
      const uint16_t* t = patch + (size_t(j) * size + i) * 4;
      std::snprintf(buf, sizeof(buf), "%s%04x,%04x,%04x,%04x", i ? " " : "", t[0], t[1], t[2], t[3]);
      s += buf;
    }
  }
  return s;
}
// The record rule: which O-F2 samples get a record (gta4_quest_n1_f2_rec bit 0 = the oracle's interior differences:
// O-F2 FAIL A vs B or the live E vs B; bit 2 = control samples too, so a neg lap proves the record path on the device),
// at most kN1F2RecMax records per session.
inline constexpr uint32_t kN1F2RecMax = 24;
inline constexpr uint32_t kN1F2RecDiffs = 4;   // the differing channels logged per record (the first in scan order)
inline constexpr uint32_t kN1F2RecPatch = 4;   // the patch side
inline bool N1F2RecDue(uint32_t rec_cvar, bool control, uint64_t interior_diffs, uint32_t logged) {
  if (!(rec_cvar & 1u) || !interior_diffs || logged >= kN1F2RecMax) return false;
  return !control || (rec_cvar & 4u);
}
inline N1ControlVerdict N1F2JudgeControl(uint8_t ctl, const N1F2Cmp& c) {
  // (c3 fix) c3 clears ALL of 813: it is judged on the interior only - a band-only difference is the inner-edge
  // class of F2 itself, not the injected write (the one right-eye "ok" of 918 was such a band FAIL) (c4) c4 writes
  // the band T1 rects magenta: judged on the band only
#if M57_MUTANT != 1
  if (ctl == kF2Ctl813) {
    if (!c.interior.n) return kCvVacuous;
    return c.interior.max_d > 0 ? kCvOk : kCvBlind;
  }
#endif
  if (ctl == kF2CtlBandT1) {
    if (!c.band.n) return kCvVacuous;
    return c.band.max_d > 0 ? kCvOk : kCvBlind;
  }
  // (c5) A shaded 1x1 against B under T4's rate map: a difference anywhere in the window is the map (whether the map
  // really differed is the sample's rate identity: N1F2RateJudge kRidCtl; kRidCtlVacuous = T4 was 1x1 - the glue
  // judges such a sample vacuous)
  if (ctl == kF2CtlRate) {
    if (!c.interior.n) return kCvVacuous;
    return c.interior.max_d > 0 || c.band.max_d > 0 ? kCvOk : kCvBlind;
  }
  // (c6) the merged scope's last rect magenta instead of drawn: a difference anywhere in the window (the band T4 rect
  // lies in the band; the band T1 rect shows where the legacy band passes read it). Whether the drop really ran is the
  // glue's (a kind-7 sample without a merged scope is vacuous there)
  if (ctl == kF2CtlMerge) {
#if M57_MUTANT == 34
    return kCvOk;  // (mutant: c6 always seen)
#endif
    if (!c.interior.n && !c.band.n) return kCvVacuous;
    return c.interior.max_d > 0 || c.band.max_d > 0 ? kCvOk : kCvBlind;
  }
  const bool seen = N1F2Judge(c) == kVdFail;
  if (ctl == kF2CtlExp && !seen && c.ref_max <= 1) return kCvVacuous;  // (a black window: x1 == x2 at codes 0 / 1)
  if (ctl == kF2CtlShift && !seen && c.shift_max <= 1) return kCvVacuous;  // (a flat window: a shift is invisible)
  if (!c.interior.n) return kCvVacuous;
  return seen ? kCvOk : kCvBlind;
}
// The O-F2 sample kind of a live F2 frame: every n-th live frame with bit 16; with bit 32 the controls replace the
// oracle in turn (c1, c2). 0 = no sample.
inline uint8_t N1F2SampleKind(uint64_t live_count, uint32_t n, bool oracle, bool neg, uint32_t& ctl_next) {
  if (!oracle || !n || live_count % n) return 0;
  if (!neg) return 1;
  const uint8_t k = uint8_t(2 + ctl_next % 2);  // 2 = c1, 3 = c2
  ++ctl_next;
  return k;
}

// ---- the edge-exact F2 (gta4_quest_n1_f2_edge bit 1) ---------------
// On O-F2 found F2(-K) not bit-exact at the INNER edge of each eye window (the band: kN1F2Inset texels at a clamped
// side; the right eye's lo_x off by 1 code on 90 % of the lap probes, 35 multi-code FAILs on both eyes); the interior
// was exact on every probe. The cause is not established (two candidates, the doc). F2-E does not depend on
// it: the band is drawn the LEGACY way - T4's own module on 823 - over the HdrTap picture, and 823 is written by T1
// only in strips around the band (the band T1). Per eye e and pixel p of e's window:
//   * p within kN1F2EdgeBand texels of a clamped side of e  -> in some legacy rect: drawn by the legacy module, whose
//     taps (<= kN1F2EdgeReach texels from p, the kN1F2Inset assumption) read 823 inside the T1 rects or outside e's
//     window (823's periphery: untouched, as today on a windowed frame) -> today's value bit for bit (T1's conversion
//     is per texel: resolve_convert_ps fetches the destination pixel's own texel, a sub-rect writes exactly the full
//     T1's values there);
//   * any other p (the interior)                           -> HdrTap, exact by O-F2's interior on the device.
// Every rect is drawn for BOTH eyes (the stereo tape replays a scope for the right eye clamped to its own window), so
// a rect from one eye's side may cover the other eye's interior: that is legacy too, exact by the same argument
// (its T1 rect is written for both eyes as well). Each rect must meet BOTH windows: a scope whose render area misses
// the left window would run unwindowed and write 823's / E's periphery (kEdMiss refuses that).
inline constexpr uint32_t kN1F2EdgeBand = kN1F2Inset;  // the legacy strip at a clamped side (= O-F2's band)
inline constexpr uint32_t kN1F2EdgeReach = kN1F2Inset;  // T4's HDR taps reach at most this far (assumption)
inline constexpr uint32_t kN1F2EdgeMaxRects = 8;
// Why a frame of the edge path fell back (the full T1 + T4 legacy over the whole window: today's picture, more
// work) or was refused at the arm (late: T1 at the arm, T4 legacy). kEdOk = the edge path ran.
enum N1F2EdgeWhy : uint8_t {
  kEdOk = 0,
  kEdNoWindow,  // no eye window recorded for T4 (open bounds / untaped / an empty window)
  kEdTooMany,   // more than kN1F2EdgeMaxRects rects after merging
  kEdMiss,      // a rect misses one eye's window
  kEdBlend,     // T4 blends colour 0 (a second draw over its pixels would not reproduce one draw) [arm]
  kEdTarget,    // T4's redirected target unknown / with depth, or E not in COLOR_ATTACHMENT
  kEdShape,     // the band T1 refused T1's shape (scale / offset / high precision / not 1:1): the full T1 ran
  kEdVrsPost,   // (builds before F2-E under foveation: T4 foveated, refused at the arm; no longer counted - kept for
                // the fb[...] line shape)
  // (F2-E under T4 foveation, N1F2FovWhy / N1F2EdgeV; counted in the f2efov[...] block, not in fb[...]) - fall back at
  // V to the full T1 + T4 legacy over the whole window under T4's own rate map (today's picture)
  kEdFovGrid,     // T4's scope took a rate map whose texel is not a whole number of coarse quads (N1F2FovGridOk)
  kEdFovRate,     // a band pass scope took a rate other than T4's scope (the whole-window legacy redraw ran instead)
  kEdFovUnknown,  // the rate of T4's own scope was not captured / not a post map (N1F2Rate level < 0)
  kEdCount
};
inline constexpr const char* kN1F2EdgeWhyNames[kEdCount] = {"ok",    "no_window", "too_many", "miss",
                                                            "blend", "target",    "shape",    "vrs_post",
                                                            "fov_grid", "fov_rate", "fov_unknown"};
// The last reason printed in f2e[... fb[...]] (the line shape; the fov reasons go to f2efov[...])
inline constexpr uint32_t kEdFbPrinted = kEdVrsPost;
struct N1F2EdgePlan {
  std::array<N1F2Rect, kN1F2EdgeMaxRects> legacy{}, t1{};
  uint32_t n = 0;
  uint8_t why = kEdOk;
};
inline bool N1F2RectMeets(const N1F2Rect& a, const N1F2Rect& b) {
  return std::max(a.x0, b.x0) < std::min(a.x1, b.x1) && std::max(a.y0, b.y0) < std::min(a.y1, b.y1);
}
inline bool N1F2RectHas(const N1F2Rect& r, uint32_t x, uint32_t y) {
  return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1;
}
// ---- F2-E under T4 foveation (gta4_quest_vrs_post bit T4) ------
// VK_KHR_fragment_shading_rate: the attachment rate of a pixel is the texel floor(x / texel), floor(y / texel) of the
// rate attachment in FRAMEBUFFER coordinates (not render-area relative); the coverage index of a multi-pixel fragment
// uses p = (x % fw) + (y % fh) * fw, i.e. a coarse fragment covers an fw x fh block aligned to multiples of its size in
// framebuffer coordinates; the scissor test zeroes coverage per sample before shading (a scissor never moves a coarse
// fragment, it only removes covered pixels). Snapping every legacy rect OUTWARD to whole rate texels (`grid` = the
// attachment texel, a multiple of 2 x kN1F2FovMaxFragment) therefore puts every coarse fragment - and every 2 x 2 quad
// of coarse fragments (the derivative group: implementation-defined, assumed aligned like the fragments) - wholly
// inside one legacy rect or wholly outside all of them: no coarse fragment is shaded partly by HdrTap and partly by the
// legacy module, and the in-window part of a fragment cut by the eye window has the same coverage in E's T4 scope and
// in a band pass (both clamped to the same window by the tape). N1F2EdgeCoversFov is the pixel-level proof.
inline constexpr uint32_t kN1F2FovMaxFragment = 4;  // the largest rate the maps carry (rate byte 10 = 4x4)
inline bool N1F2FovGridOk(uint32_t texel) {
  return texel >= 2 * kN1F2FovMaxFragment && texel % (2 * kN1F2FovMaxFragment) == 0;
}
// r snapped outward to multiples of `grid` (0: r), clamped to the image (the image border is a framebuffer edge: it
// cuts a coarse fragment the same way in every pass).
inline N1F2Rect N1F2SnapOut(const N1F2Rect& r, uint32_t grid, uint32_t w, uint32_t h) {
  if (!grid) return r;
#if M57_MUTANT == 11
  // (mutant: snapped inward)
  return N1F2Rect{std::min((r.x0 + grid - 1) / grid * grid, w), std::min((r.y0 + grid - 1) / grid * grid, h),
                  std::min(r.x1 / grid * grid, w), std::min(r.y1 / grid * grid, h)};
#else
  return N1F2Rect{r.x0 / grid * grid, r.y0 / grid * grid, std::min((r.x1 + grid - 1) / grid * grid, w),
                  std::min((r.y1 + grid - 1) / grid * grid, h)};
#endif
}
// The legacy strips of both eye windows (image w x h), merged (equal rows and touching columns, or equal columns and
// touching rows, or one inside the other), and their T1 rects (each strip grown by `reach` texels on every side, clamped
// to the image). A window side at the image border is not clamped by HdrTap (open bound): no strip there.
// `grid` (F2-E under foveation: T4's rate attachment texel; 0 = full rate, today's plan): every strip snapped outward
// to whole rate texels before the merge; the T1 rects are the SNAPPED rects grown by `reach`.
inline N1F2EdgePlan N1F2EdgePlanOf(const std::array<N1F2Rect, 2>& win, uint32_t w, uint32_t h,
                                   uint32_t band = kN1F2EdgeBand, uint32_t reach = kN1F2EdgeReach,
                                   uint32_t grid = 0) {
  N1F2EdgePlan p;
  std::vector<N1F2Rect> s;
  std::array<N1F2Rect, 2> wc{};
#if M57_MUTANT == 10
  grid = 0;  // (mutant: the rects not snapped under foveation)
#endif
  const auto push = [&](const N1F2Rect& r) { s.push_back(N1F2SnapOut(r, grid, w, h)); };
  for (uint32_t e = 0; e < 2; ++e) {
    N1F2Rect W = win[e];
    W.x1 = std::min(W.x1, w);
    W.y1 = std::min(W.y1, h);
    if (W.Empty()) return p.why = kEdNoWindow, p;
    wc[e] = W;
    if (W.x0 > 0) push({W.x0, W.y0, std::min(W.x0 + band, W.x1), W.y1});
#if M57_MUTANT != 4
    if (W.x1 < w) push({W.x1 > W.x0 + band ? W.x1 - band : W.x0, W.y0, W.x1, W.y1});
#endif
    if (W.y0 > 0) push({W.x0, W.y0, W.x1, std::min(W.y0 + band, W.y1)});
    if (W.y1 < h) push({W.x0, W.y1 > W.y0 + band ? W.y1 - band : W.y0, W.x1, W.y1});
  }
  for (bool merged = true; merged;) {
    merged = false;
    for (size_t i = 0; i < s.size() && !merged; ++i)
      for (size_t j = i + 1; j < s.size() && !merged; ++j) {
        const N1F2Rect a = s[i], b = s[j];
        const bool rows = a.y0 == b.y0 && a.y1 == b.y1 && a.x0 <= b.x1 && b.x0 <= a.x1;
        const bool cols = a.x0 == b.x0 && a.x1 == b.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
        const bool a_in_b = a.x0 >= b.x0 && a.x1 <= b.x1 && a.y0 >= b.y0 && a.y1 <= b.y1;
        const bool b_in_a = b.x0 >= a.x0 && b.x1 <= a.x1 && b.y0 >= a.y0 && b.y1 <= a.y1;
        if (!rows && !cols && !a_in_b && !b_in_a) continue;
        s[i] = {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
        s.erase(s.begin() + std::ptrdiff_t(j));
        merged = true;
      }
  }
  if (s.size() > kN1F2EdgeMaxRects) return p.why = kEdTooMany, p;
#if M57_MUTANT == 12
  // (mutant: the T1 rects not extended to the snapped rects - the unsnapped plan's T1 rects)
  if (grid) {
    const N1F2EdgePlan u = N1F2EdgePlanOf(win, w, h, band, reach, 0);
    for (size_t i = 0; i < s.size(); ++i) {
      p.legacy[p.n] = s[i];
      p.t1[p.n] = i < u.n ? u.t1[i] : u.t1[0];
      ++p.n;
    }
    return p;
  }
#endif
  for (size_t i = 0; i < s.size(); ++i) {
    const N1F2Rect& r = s[i];
#if M57_MUTANT == 5
    const uint32_t g = reach > 0 ? reach - 1 : 0;
#else
    const uint32_t g = reach;
#endif
    const N1F2Rect t{r.x0 > g ? r.x0 - g : 0, r.y0 > g ? r.y0 - g : 0, std::min(r.x1 + g, w), std::min(r.y1 + g, h)};
    for (uint32_t e = 0; e < 2; ++e)
      if (!N1F2RectMeets(r, wc[e]) || !N1F2RectMeets(t, wc[e])) return p.why = kEdMiss, p;
    p.legacy[p.n] = r;
    p.t1[p.n] = t;
    ++p.n;
  }
  return p;
}
// The proof obligation of a plan, checked pixel by pixel (host tests; O(window * rects)): for each eye, every window
// pixel within `band` of a clamped side is in a legacy rect, and every tap of every legacy pixel (Chebyshev distance
// <= reach) that lies inside the eye's window is inside a T1 rect. (Taps outside the window read 823's periphery,
// which neither path writes on a windowed frame.)
inline bool N1F2EdgeCovers(const N1F2EdgePlan& p, const std::array<N1F2Rect, 2>& win, uint32_t w, uint32_t h,
                           uint32_t band = kN1F2EdgeBand, uint32_t reach = kN1F2EdgeReach) {
  const auto in_any = [](const std::array<N1F2Rect, kN1F2EdgeMaxRects>& rs, uint32_t n, uint32_t x, uint32_t y) {
    for (uint32_t i = 0; i < n; ++i)
      if (N1F2RectHas(rs[i], x, y)) return true;
    return false;
  };
  for (uint32_t e = 0; e < 2; ++e) {
    N1F2Rect W = win[e];
    W.x1 = std::min(W.x1, w);
    W.y1 = std::min(W.y1, h);
    if (W.Empty()) continue;
    const N1F2Rect in = N1F2Interior(W, w, h, band);
    for (uint32_t y = W.y0; y < W.y1; ++y)
      for (uint32_t x = W.x0; x < W.x1; ++x) {
        const bool legacy = in_any(p.legacy, p.n, x, y);
        if (!N1F2RectHas(in, x, y) && !legacy) return false;
        if (!legacy) continue;
        for (uint32_t ty = y > reach ? y - reach : 0; ty <= std::min(y + reach, h - 1); ++ty)
          for (uint32_t tx = x > reach ? x - reach : 0; tx <= std::min(x + reach, w - 1); ++tx)
            if (N1F2RectHas(W, tx, ty) && !in_any(p.t1, p.n, tx, ty)) return false;
      }
  }
  return true;
}
// The proof obligation of a plan under T4's rate map (texel `grid`; host tests): N1F2EdgeCovers, and for each eye every
// cell of 2 x kN1F2FovMaxFragment pixels aligned in framebuffer coordinates (the largest coarse quad) is, inside the
// eye's window, wholly legacy or wholly not; a not-legacy cell lies wholly in the interior (HdrTap's exact region); every
// pixel of a legacy cell - also outside the window: a coarse fragment cut by the window is shaded at its centre, which
// may lie outside - taps (Chebyshev <= reach) inside the window only T1 rects.
inline bool N1F2EdgeCoversFov(const N1F2EdgePlan& p, const std::array<N1F2Rect, 2>& win, uint32_t w, uint32_t h,
                              uint32_t band = kN1F2EdgeBand, uint32_t reach = kN1F2EdgeReach) {
  if (!N1F2EdgeCovers(p, win, w, h, band, reach)) return false;
  const auto in_any = [](const std::array<N1F2Rect, kN1F2EdgeMaxRects>& rs, uint32_t n, uint32_t x, uint32_t y) {
    for (uint32_t i = 0; i < n; ++i)
      if (N1F2RectHas(rs[i], x, y)) return true;
    return false;
  };
  constexpr uint32_t q = 2 * kN1F2FovMaxFragment;
  for (uint32_t e = 0; e < 2; ++e) {
    N1F2Rect W = win[e];
    W.x1 = std::min(W.x1, w);
    W.y1 = std::min(W.y1, h);
    if (W.Empty()) continue;
    const N1F2Rect in = N1F2Interior(W, w, h, band);
    for (uint32_t cy = W.y0 / q * q; cy < W.y1; cy += q)
      for (uint32_t cx = W.x0 / q * q; cx < W.x1; cx += q) {
        int kind = -1;  // -1 none seen, 0 not legacy, 1 legacy
        bool interior = true;
        for (uint32_t y = std::max(cy, W.y0); y < std::min(cy + q, W.y1); ++y)
          for (uint32_t x = std::max(cx, W.x0); x < std::min(cx + q, W.x1); ++x) {
            const int k = in_any(p.legacy, p.n, x, y) ? 1 : 0;
            if (kind >= 0 && k != kind) return false;  // (a coarse quad split between HdrTap and the legacy module)
            kind = k;
            interior = interior && N1F2RectHas(in, x, y);
          }
        if (kind == 0 && !interior) return false;
        if (kind != 1) continue;
        for (uint32_t y = cy; y < std::min(cy + q, h); ++y)
          for (uint32_t x = cx; x < std::min(cx + q, w); ++x)
            for (uint32_t ty = y > reach ? y - reach : 0; ty <= std::min(y + reach, h - 1); ++ty)
              for (uint32_t tx = x > reach ? x - reach : 0; tx <= std::min(x + reach, w - 1); ++tx)
                if (N1F2RectHas(W, tx, ty) && !in_any(p.t1, p.n, tx, ty)) return false;
      }
  }
  return true;
}
// The rate identity of a scope (quest_stereo::NdVrsPostScopeRate): level 0 = 1x1 (no rate attachment), 1..4 = the post
// map of that level; view = the rate attachment's VkImageView handle value, texel = its texel size. level < 0: unknown
// (no open recorded scope, or a rate attachment that is not a post map). Two scopes shade alike only with the same map
// image AND the same texel size (VK_KHR_fragment_shading_rate: the attachment texel of pixel (x, y) is
// (floor(x / texel), floor(y / texel)) in framebuffer coordinates).
struct N1F2Rate {
  int32_t level = -1;
  uint64_t view = 0;
  uint32_t texel = 0;
};
inline bool N1F2RateSame(const N1F2Rate& a, const N1F2Rate& b) {
  return a.level >= 0 && b.level >= 0 && a.level == b.level && a.view == b.view && a.texel == b.texel;
}
// Why an F2-E frame cannot take the band path under T4's scope rate (kEdOk: it can; grid = N1F2FovGrid). `hint` = the
// post-hint word the band passes would begin with (quest_vrspost::HintFor for T4's index): a map T4's scope took
// although its own hint rule gives no word cannot be reproduced by hinting the band passes - unknown (the captured
// level / view / texel are kept, the fallback pass is checked against them).
inline uint8_t N1F2FovWhy(const N1F2Rate& t4, uint32_t hint) {
  if (t4.level < 0) return kEdFovUnknown;
#if M57_MUTANT != 17
  if (t4.level > 0 && !hint) return kEdFovUnknown;
#else
  (void)hint;  // (mutant: a map without T4's hint word taken for a reproducible one)
#endif
  if (t4.level > 0 && !N1F2FovGridOk(t4.texel)) return kEdFovGrid;
  return kEdOk;
}
inline uint32_t N1F2FovGrid(const N1F2Rate& t4) { return t4.level > 0 ? t4.texel : 0u; }
// The rate identity every pass of N1F2EdgeBand must take on an F2-E frame (expect_level; -1 = not checked): T4's
// captured rate whenever it is known - also 1x1 (a band pass that takes a map while T4 shaded 1x1 becomes a counted
// fov_rate fallback instead of a silent difference) and also a map T4's hint rule does not ask for (MINOR-4: the
// fallback pass begun without the word shades 1x1 - a mismatch, counted broken). -1 only when T4's rate was not
// captured (NdVrsPostScopeRate -1: no open scope / not a post map / a non-square texel).
inline int32_t N1F2BandExpect(const N1F2Rate& t4) {
#if M57_MUTANT == 16
  return t4.level > 0 ? t4.level : -1;  // (mutant: the 1x1 band passes not checked)
#else
  return t4.level >= 0 ? t4.level : -1;
#endif
}
// The rate identity verdict of one O-F2 sample on an F2-E frame: e = T4's own scope in E, a = replay A's scope,
// a_bands = every band pass of A took A's rate, b = replay B's scope. ok: A, its band passes and B all took E's map
// (the comparison runs under the same rate map as the picture); bad: any other (the sample is not judged: counted).
// c5 (A begun without the map on purpose): ctl when B took E's map and A (with its band passes) shaded 1x1 while E's
// map is coarse; ctl_vacuous when E's T4 was 1x1 (nothing to see).
enum N1F2Rid : uint8_t { kRidOk = 0, kRidBad, kRidCtl, kRidCtlVacuous, kRidCount };
inline constexpr const char* kN1F2RidNames[kRidCount] = {"ok", "bad", "ctl", "ctl_vacuous"};
inline uint8_t N1F2RateJudge(const N1F2Rate& e, const N1F2Rate& a, bool a_bands, const N1F2Rate& b, bool c5) {
  if (c5) {
    if (!N1F2RateSame(e, b)) return kRidBad;
    if (e.level == 0) return kRidCtlVacuous;
    return a.level == 0 && a_bands ? kRidCtl : kRidBad;
  }
#if M57_MUTANT == 14
  return kRidOk;  // (mutant: the rate identity ignored)
#else
  return N1F2RateSame(e, a) && a_bands && N1F2RateSame(e, b) ? kRidOk : kRidBad;
#endif
}
// The f2efov[...] tallies (n1_cvars.inc): F2-E frames whose T4 scope took a rate map (or whose rate is unknown), of
// them exact (the band path) / fallen back by fov reason (grid, rate, unknown) / by any other reason (other: fb[...]
// or broken); the legacy rect area of those frames unsnapped / snapped and the T1 rect area (texels, summed over rects:
// the cost of the snapping); the O-F2 samples' rate verdicts (N1F2RateJudge) and those taken under a coarse map.
// e_*: the live picture itself - E's eye window copied right after the band work at V on oracle samples (kind 1) of
// exact frames and compared with replay B by the strict judge (N1F2FovNoteE): n = eyes compared, pass / fail by verdict
// (vacuous / invalid: neither), the largest interior / band difference.
// (MINOR-5) keep: T4's own live pipeline was a coverage (KEEP: 1x1 under any map) pipeline on a fov frame (t4_keep),
// and of the N1-hinted scopes (band passes, O-F2's replays) that took a map and drew: all (n1_scopes) and those whose
// pipeline is KEEP (n1_keep) - the stereo layer's own tally (quest_stereo::NdN1PostCounts).
struct N1F2FovTally {
  uint64_t frames = 0, exact = 0, other = 0;
  std::array<uint64_t, 3> fb{};  // grid, rate, unknown
  uint64_t px_band0 = 0, px_band = 0, px_t1 = 0;
  std::array<uint64_t, kRidCount> rid{};
  uint64_t rid_fov = 0;
  uint64_t e_n = 0, e_pass = 0, e_fail = 0;
  uint32_t e_imax = 0, e_bmax = 0;
  uint64_t t4_keep = 0, n1_scopes = 0, n1_keep = 0;
  // (f2e-fov-fix) V's place against TAA's hook on F2-E frames whose T4 left TAA due (N1F2NoteVOrder): before = V ran
  // with TAA still due (the band passes and E's copy see T4's own output: today's TAA input); after = TAA had
  // already blitted into E when V ran (expected 0: the band then overwrote TAA's output and E's copy compared TAA's
  // picture with replay B - the lap)
  uint64_t v_taa_before = 0, v_taa_after = 0;
  // E-vs-B eyes whose E copy was followed by TAA's write into E on the same frame (N1F2NoteTaaAfterE): the eyes
  // that really exercised "V before TAA" (vtaa before > 0 alone does not prove it: a LITE frame with every eye
  // reset / a refused frame writes nothing into E)
  uint64_t e_taa = 0;
};
// One F2-E frame at V: `fov` = T4's scope rate level != 0; `exact` = the band path ran; `why` = the fallback reason.
// a fov_rate fallback is counted also when T4 shaded 1x1 (a band pass took a map T4 did
// not: frames and fb[rate] then include it - not a silent fallback).
inline void N1F2FovNoteFrame(N1F2FovTally& t, bool fov, uint8_t why, bool exact) {
  if (!fov && (exact || why != kEdFovRate)) return;
  ++t.frames;
  if (exact) {
    ++t.exact;
    return;
  }
#if M57_MUTANT != 13
  if (why == kEdFovGrid) ++t.fb[0];
  else if (why == kEdFovRate) ++t.fb[1];
  else if (why == kEdFovUnknown) ++t.fb[2];
  else ++t.other;
#endif
}
inline void N1F2FovNoteSample(N1F2FovTally& t, uint8_t rid, const N1F2Rate& e) {
  ++t.rid[rid < kRidCount ? rid : kRidBad];
  if (rid == kRidOk && e.level > 0) ++t.rid_fov;
}
// whether an O-F2 sample also copies E's window (the live picture) for the E-vs-B check: the plain oracle (kind 1: a
// control changes E's band - c4 magenta - or 813 - c3) on an F2-E frame whose band work ran exactly (a fallback
// whole-window redraw is today's picture by its own rate check; kEdTarget / broken leave HdrTap's band) and E's
// format is the scratch pair's (byte-identical layout).
inline bool N1F2EDue(uint8_t kind, bool edge_exact, bool format_same) {
#if M57_MUTANT == 18
  return kind != 0 && edge_exact && format_same;  // (mutant: E compared on control samples too)
#else
  return kind == 1 && edge_exact && format_same;
#endif
}
// E keeps its older content in the channels T4's colour write mask leaves out (the scratch pair holds the clear value
// there): those bytes of E's copy take B's before the compare (RGBA8: byte k = component k; mask bit k = VK component
// k, R G B A). Returns the channels masked (0: T4 writes RGBA).
inline uint32_t N1F2MaskUnwritten(uint8_t* e, const uint8_t* b, size_t pixels, uint32_t write_mask) {
  const uint32_t skip = ~write_mask & 0xFu;
  if (!skip) return 0;
  for (size_t i = 0; i < pixels; ++i)
    for (uint32_t k = 0; k < 4; ++k)
      if (skip & (1u << k)) e[i * 4 + k] = b[i * 4 + k];
  return skip;
}
// One eye of the E-vs-B check: the strict verdict (interior AND band exact) of E against replay B.
inline N1Verdict N1F2FovNoteE(N1F2FovTally& t, const N1F2Cmp& c) {
  const N1Verdict v = N1F2JudgeStrict(c);
  ++t.e_n;
#if M57_MUTANT == 15
  if (v == kVdPass || v == kVdFail) ++t.e_pass;  // (mutant: an E that differs from B counted as a pass)
#else
  if (v == kVdPass) ++t.e_pass;
  if (v == kVdFail) ++t.e_fail;
#endif
  t.e_imax = std::max(t.e_imax, c.interior.max_d);
  t.e_bmax = std::max(t.e_bmax, c.band.max_d);
  return v;
}
// (f2e-fov-fix) whether O-F2's V (the F2-E band work at V and the oracle's replays / E's copy) runs at this command of
// the record loop. V is due at the first command after T4 that is not a render-phase marker - and, new, AT a marker
// when TAA's hook is due at that same command: the loop runs V before TAA's hook (graphics_system.cpp record loop), so
// V can never come after TAA's blit into E. Before the fix a marker right after T4 (the kCompositePostFx kEnd of the
// post-FX scope: ScopedRenderPhaseMarker around sub_822D1710) moved V to the next command - after TAA. `taa_due` =
// taa_due_ (SIZE_MAX: TAA not armed / done).
inline bool N1F2VDue(size_t index, size_t v, bool marker, size_t taa_due) {
  if (v == SIZE_MAX || index <= v) return false;
#if M57_MUTANT == 22
  (void)taa_due;
  return !marker;  // (mutant: the pre-fix rule - a marker defers V past TAA)
#else
  return !marker || index >= taa_due;
#endif
}
// V's place against TAA on an F2-E frame (f2efov vtaa[before,after]): `taa_due_at_t4` = TAA's hook was armed and still
// due right after T4's live draw (N1F2NoteT4Rate); `taa_due_now` = it is still due when V runs. Not armed at T4: not
// counted (TAA off / refused: nothing to be after).
inline void N1F2NoteVOrder(N1F2FovTally& t, bool taa_due_at_t4, bool taa_due_now) {
  if (!taa_due_at_t4) return;
#if M57_MUTANT == 23
  (void)taa_due_now;
  ++t.v_taa_before;  // (mutant: V after TAA counted as before)
#else
  if (taa_due_now) ++t.v_taa_before;
  else ++t.v_taa_after;
#endif
}
// TaaAtCommand's end (nd_taa.inc finish: `wrote` = TAA's output reached the composite target - E on an F2 frame): when
// O-F2's sample of THIS frame copied E (`pending`, `same_frame` = the sample's frame is the current one, `e_eyes` = the
// eyes whose E window was copied), those eyes are counted f2efov vtaa[..,e_taa]. A sample of an earlier frame or no E
// copy: not counted. TAA before V on the same frame is never counted (V had not sampled yet: `same_frame` false / not
// pending) - the validator then sees e_taa 0 and vtaa after > 0.
inline void N1F2NoteTaaAfterE(N1F2FovTally& t, bool wrote, bool pending, bool same_frame, uint32_t e_eyes) {
#if M57_MUTANT == 24
  (void)same_frame;
  if (!wrote || !pending) return;  // (mutant: a pending sample of an earlier frame counted too)
#else
  if (!wrote || !pending || !same_frame) return;
#endif
  t.e_taa += (e_eyes & 1u) + ((e_eyes >> 1) & 1u);
}
inline uint64_t N1F2RectsArea(const N1F2Rect* r, uint32_t n) {
  uint64_t a = 0;
  for (uint32_t i = 0; i < n; ++i)
    if (!r[i].Empty()) a += uint64_t(r[i].x1 - r[i].x0) * (r[i].y1 - r[i].y0);
  return a;
}
// T1 at its own place under F2-E (replaces N1F2KeyInPlace while gta4_quest_n1_f2_edge bit 1 is on): a forgiven
// foreign-key write keeps T1 in place as before (F2-K's own proof); the O-F2 sample slots alternate - even slots in
// place, odd slots band-checked (T1 deferred, the band T1 written at V, the full T1 recorded between the replays A and
// B: A then reads the band-only 823 - the sub-rect conversion and the reach). An in-place slot is THE end-to-end check
// of F2-E: B = T4 legacy on the 823 T1 wrote at its own place (today's picture), recorded first; then the band T1 at V
// (after T4) and A = HdrTap + the legacy band passes on that band-T1 823 (F2-E's picture): any change of 813 between
// T1's place and V shows in the band as well as in the interior (N1F2EdgeOracleSteps). In place for either rule
// (address / key): the slot does not depend on the key rule's proof.
inline bool N1F2EdgeInPlace(bool key_rule, bool oracle, uint32_t n, uint64_t live_next, bool foreign) {
#if M57_MUTANT == 7
  if (!key_rule || !oracle || !n) return false;  // (no in-place slot under the address rule)
#else
  if (!oracle || !n) return false;
#endif
  if (key_rule && foreign) return true;
#if M57_MUTANT == 6
  return live_next % n == 0;
#else
  return live_next % n == 0 && (live_next / n) % 2 == 0;
#endif
}
// The steps of O-F2's replays on an F2-E frame (N1F2V):
//   in place + an exact plan: B first (legacy on the in-place 823), then the band T1 at V (the GPU write forced: the
//     lossless reuse must not skip it), then A with the band passes - "T1 at its own place" against "band T1 at V";
//   band-checked: A first (band passes on the band-T1 823 written at V for E), then the full T1 at V (unless one
//     already stood: the fallback / a shape the band T1 refused), then B.
// Not an F2-E frame: A then B, nothing recorded between them (today's O-F2).
struct N1F2EdgeSteps {
  bool b_first = false, band_t1_for_a = false, full_t1_for_b = false;
};
inline N1F2EdgeSteps N1F2EdgeOracleSteps(bool edge, bool inplace, bool plan_exact, bool t1_done) {
  N1F2EdgeSteps s;
  if (!edge) return s;
  if (inplace) {
#if M57_MUTANT != 8
    s.b_first = s.band_t1_for_a = plan_exact;
#endif
    return s;
  }
  s.full_t1_for_b = !t1_done;
  return s;
}
// The eye windows moved since the last whole-eye frame (whose T1 wrote all of 823): the part of 823 outside the
// current window may hold an older picture under F2-E than on the path without F2 (there the last frame of the old
// window wrote its whole window; under F2-E only its band T1 rects). Legacy band taps that read outside the window
// would then differ. Not fixable after the fact (the old window's 813 is gone): counted f2e[wdirty] on every F2-E
// frame while set, cleared by a whole-eye frame.
inline bool N1F2WinDirty(bool dirty, bool whole_eye, bool window_changed) {
  if (whole_eye) return false;
#if M57_MUTANT == 9
  return window_changed;
#else
  return dirty || window_changed;
#endif
}
// The eye-window history of F2-E. On a windowed frame neither path writes 823 outside the window (the stereo tape
// clamps every eye scope, T1's too), and the legacy taps - of F2-E's band passes and of today's whole-window T4 alike -
// read up to kN1F2EdgeReach texels beyond it (N1F2EdgeCovers: "taps outside the window read 823's periphery, which
// neither path writes"). That periphery is equal on both paths only while both wrote the same texels since the last
// whole-eye frame (which writes all of 823 on both). Under F2-E a band-T1 frame writes only the band T1 rects of the
// window; the path without F2-E writes the whole window. So after a band-T1 frame the window's interior may hold an
// older 823 than the path without F2-E; when the window then moves or shrinks, part of that interior can lie within
// reach OUTSIDE the new window, and every frame from the move to the next whole-eye frame may differ from the path
// without F2-E - with F2 refused too: the history already differs, the old window's 813 is gone and nothing recorded
// later can restore it. A move with no band-T1 frame since the last whole-eye frame leaves both histories equal (both
// paths ran the same writes). Hence:
//   * N1F2WinRefuse: F2-E is refused at the arm while the windows moved since the last whole-eye frame (fail closed:
//     no frame counts as exact F2-E on a history not proven equal; refused frames run today's path). With
//     debug.gta4.eye_window_refresh 0 (no whole-eye frame ever) that is the rest of the launch. This DETECTS, it does
//     not restore exactness: an unproven frame's picture is the same with or without the refusal (the history already
//     differs), and a move with no band since the whole-eye frame would be exact anyway; what the rule buys is honest
//     counters (f2e[exact] never counts such a frame) and the validator's FAIL on `unproven`. Its price: F2 off for the
//     frames up to the next whole-eye frame after any move;
//   * `unproven`: a move after at least one band-T1 frame since the last whole-eye frame - every frame from it to the
//     next whole-eye frame is counted (f2ewin[unproven]): its picture is NOT proven equal to the path without F2-E (the
//     validator FAILs n1f2e on it). O-F2 cannot see this class: its replays A and B read the same 823.
struct N1F2WinHist {
  bool dirty = false;     // the windows moved since the last whole-eye frame (N1F2WinDirty)
  bool band = false;      // a band T1 was recorded since the last whole-eye frame
  bool unproven = false;  // a move while `band`: not proven equal until the next whole-eye frame
};
// Once per frame (N1TailPlan, before the record loop) with this frame's window bits.
inline N1F2WinHist N1F2WinFrame(N1F2WinHist h, bool whole_eye, bool window_changed) {
#if M57_MUTANT == 27
  if (whole_eye) return N1F2WinHist{h.dirty, false, h.unproven};  // (mutant: a whole-eye frame proves nothing)
#else
  if (whole_eye) return N1F2WinHist{};
#endif
  h.dirty = N1F2WinDirty(h.dirty, false, window_changed);
#if M57_MUTANT != 26
  if (window_changed && h.band) h.unproven = true;
#endif
  return h;
}
// N1TailPlan saw this frame's window serial `now` (quest_stereo::NdEyeWindowFrame; one per recorded frame) after
// `last` (0: none yet): frames it did not see (TAIL / census off for a while) may have moved the windows - taken as a
// move (fail closed).
inline bool N1F2WinGap(uint64_t last, uint64_t now) {
#if M57_MUTANT == 30
  return false;  // (mutant: unseen frames trusted)
#else
  return last != 0 && now > last + 1;
#endif
}
// A band T1 was recorded into 823 this frame (N1F2EdgeT1, the band taken).
inline void N1F2WinNoteBand(N1F2WinHist& h) { h.band = true; }
// The arm (T4, an edge frame): refuse F2-E.
inline bool N1F2WinRefuse(const N1F2WinHist& h) {
#if M57_MUTANT == 25
  return false;  // (mutant: F2-E resumes after a move before the whole-eye frame)
#else
  return h.dirty;
#endif
}
// (REPORT.md [P1] F2E) The band T1 records one dynamic-rendering scope per rect into the SAME attachment (823's view),
// LOAD / STORE, and the rects overlap (the top strip crosses the vertical strips). vkCmdEndRendering orders nothing
// against a later render pass instance, even with the same
// attachments: without a dependency the next scope's LOAD (COLOR_ATTACHMENT_READ at COLOR_ATTACHMENT_OUTPUT) races the
// previous scope's STORE (COLOR_ATTACHMENT_WRITE at COLOR_ATTACHMENT_OUTPUT) on the overlap - a READ-AFTER-WRITE hazard
// (syncval with syncval_load_op_after_store_op_validation: 2 on the real plan). The dependency below, recorded between
// consecutive band scopes, is band T4's own (N1F2EdgeBand): a global memory barrier COLOR_ATTACHMENT_OUTPUT ->
// COLOR_ATTACHMENT_OUTPUT, COLOR_ATTACHMENT_WRITE -> COLOR_ATTACHMENT_READ | WRITE. Load and store operations of a
// colour attachment both execute in COLOR_ATTACHMENT_OUTPUT (LOAD reads with COLOR_ATTACHMENT_READ, CLEAR / STORE write
// with COLOR_ATTACHMENT_WRITE; the conversion draw's colour writes too), so the barrier's first scope holds every write
// of the earlier scopes into 823 and its second scope the next scope's load, draw and store: RAW (store -> load), WAW
// (store -> draw / store) and WAR (load -> later writes: an execution dependency suffices) are all ordered. No layout
// changes (COLOR_ATTACHMENT_OPTIMAL throughout). The first scope needs none here: RecordResolveConversion's own image
// barrier before the loop already orders it after 823's previous user (srcStage / srcAccess from 823's layout ->
// FRAGMENT_SHADER | COLOR_ATTACHMENT_OUTPUT, COLOR_ATTACHMENT_READ | WRITE - the same barrier as the full conversion).
// The right eye: the barrier is a VkMemoryBarrier (no image): the stereo layer's WPipelineBarrier takes it as "shared"
// and runs RightFlush first (the queued right-eye replays of the earlier scopes execute into the frame's primary before
// it) and then records it on the primary, where it orders everything before it - the left scopes and the executed
// right-eye replays (the right eye writes 823's twin: a global barrier covers every image) - against everything after.
// `drawn_before`: band scopes already recorded by this conversion. Vulkan's numeric values (static_asserted at use).
inline constexpr uint32_t kN1VkStageColorAttachmentOutput = 0x400u;
inline constexpr uint32_t kN1VkAccessColorAttachmentRead = 0x80u, kN1VkAccessColorAttachmentWrite = 0x100u;
struct N1F2ScopeDep {
  bool needed = false;
  uint32_t src_stage = 0, dst_stage = 0, src_access = 0, dst_access = 0;
};
inline N1F2ScopeDep N1F2BandT1Dep(uint32_t drawn_before) {
  N1F2ScopeDep d;
#if M57_MUTANT == 28 || defined(N1_F2_T1_DEP_OFF)
  (void)drawn_before;
  return d;  // (mutant / the regression test's control: no dependency - today's band T1)
#else
  if (!drawn_before) return d;
  d.needed = true;
  d.src_stage = d.dst_stage = kN1VkStageColorAttachmentOutput;
  d.src_access = kN1VkAccessColorAttachmentWrite;
#if M57_MUTANT == 29
  d.dst_access = kN1VkAccessColorAttachmentRead;  // (mutant: the next scope's writes not in the second scope)
#else
  d.dst_access = kN1VkAccessColorAttachmentRead | kN1VkAccessColorAttachmentWrite;
#endif
  return d;
#endif
}
// The render area of one band T1 scope: rect q (offset qx, qy, extent qw x qh) cut to T1's destination rectangle (dx,
// dy, dw x dh). False: empty (no scope is begun for it, and it does not count as drawn).
inline bool N1F2BandClip(int64_t qx, int64_t qy, uint64_t qw, uint64_t qh, int64_t dx, int64_t dy, uint64_t dw,
                         uint64_t dh, N1F2Rect* out) {
  const int64_t x0 = std::max(qx, dx), y0 = std::max(qy, dy);
  const int64_t x1 = std::min<int64_t>(qx + int64_t(qw), dx + int64_t(dw));
  const int64_t y1 = std::min<int64_t>(qy + int64_t(qh), dy + int64_t(dh));
  if (x1 <= x0 || y1 <= y0 || x0 < 0 || y0 < 0) return false;
  *out = N1F2Rect{uint32_t(x0), uint32_t(y0), uint32_t(x1), uint32_t(y1)};
  return true;
}
// (F2-E form A; gta4_quest_n1_f2_band, latched per frame in N1Frame::f2_band) one dynamic-rendering scope per band kind
// instead of one per rect: bit 1 the band T1 (RecordResolveConversion), bit 2 the band T4 (N1F2EdgeBand). 0 = today's
// scope per rect (default). The merged scope's render area is the bounding rectangle of today's per-rect render areas;
// inside it, one draw per rect in today's order, each with today's render area as its scissor. Exact: the same draws
// with the same scissors in the same order (primitive rasterization order inside one scope: the later draw's write
// stays on a shared pixel, as the later scope's today); a scope boundary with LOAD / STORE on the same attachment
// preserves every value (removing it changes none); the draws never read what they write (T1 reads 813 and writes 823;
// T4 reads 823 and its own inputs and writes E without blending colour 0: the arm refuses blend); a pixel of the
// bounding area outside every scissor is not written (LOAD keeps it; the stereo tape clamps the area and each scissor
// into the eye window as today). Risk (design 4.1 risk 1): a scope with three draws over a large area may be binned by
// the driver (HwBinning: a Binning stage and load / store of the whole area) - only a device trace (ovrgpuprofiler -t)
// shows the mode; f2eband[area[t1,t4]] reports the merged scopes' render area so the trace's surfaces can be matched.
// The two bits are independent (1 / 2 isolate T1 / T4 on a device A/B).
inline constexpr uint32_t kN1F2BandMergeT1 = 1u, kN1F2BandMergeT4 = 2u, kN1F2BandMergeMask = 3u;
inline constexpr uint32_t kN1F2BandMergeMax = 8;  // (the band rect arrays' capacity: n1_f2_band_rects_, f2e_rects)
struct N1F2BandMerge {
  bool ok = false;      // false: an input rect not representable (no clip: a negative origin / empty) - today's loop
  uint32_t n = 0;       // draws in the merged scope (one per rect kept, in the input order)
  uint32_t clipped = 0;  // rects the clip left empty (no draw; today: no scope - f2ewin[t1clip])
  std::array<N1F2Rect, kN1F2BandMergeMax> scissor{};  // draw i's scissor = today's scope i's render area
  N1F2Rect area{};      // the merged scope's render area: the bounding rectangle of the scissors (empty when n = 0)
};
// `rx, ry, rw, rh`: the rects (offset / extent as VkRect2D holds them), `count` <= kN1F2BandMergeMax. `clip`: cut each
// rect to the destination rectangle (dx, dy, dw x dh) as today's band T1 does (N1F2BandClip; an empty cut is skipped
// and counted); without it (band T4: today's render area is the rect itself) every rect must be non-empty with a
// non-negative origin, else !ok and the caller keeps today's loop.
inline N1F2BandMerge N1F2BandMergeOf(const int64_t* rx, const int64_t* ry, const uint64_t* rw, const uint64_t* rh,
                                     uint32_t count, bool clip, int64_t dx = 0, int64_t dy = 0, uint64_t dw = 0,
                                     uint64_t dh = 0) {
  N1F2BandMerge m;
  if (count > kN1F2BandMergeMax) return m;
  for (uint32_t i = 0; i < count; ++i) {
    N1F2Rect r;
    if (clip) {
      if (!N1F2BandClip(rx[i], ry[i], rw[i], rh[i], dx, dy, dw, dh, &r)) {
        ++m.clipped;
        continue;
      }
    } else {
      if (rx[i] < 0 || ry[i] < 0 || !rw[i] || !rh[i] || rx[i] + int64_t(rw[i]) > int64_t(UINT32_MAX) ||
          ry[i] + int64_t(rh[i]) > int64_t(UINT32_MAX))
        return N1F2BandMerge{};
      r = N1F2Rect{uint32_t(rx[i]), uint32_t(ry[i]), uint32_t(rx[i] + int64_t(rw[i])), uint32_t(ry[i] + int64_t(rh[i]))};
    }
#if M57_MUTANT == 32
    m.scissor[m.n] = m.n ? m.scissor[0] : r;  // (mutant: the scissor not updated between the draws)
#else
    m.scissor[m.n] = r;
#endif
    if (!m.n) {
      m.area = r;
    } else {
      m.area.x0 = std::min(m.area.x0, r.x0);
      m.area.y0 = std::min(m.area.y0, r.y0);
      m.area.x1 = std::max(m.area.x1, r.x1);
      m.area.y1 = std::max(m.area.y1, r.y1);
    }
    ++m.n;
  }
#if M57_MUTANT == 31
  if (m.n) --m.n;  // (mutant: the last draw dropped)
#endif
#if M57_MUTANT == 33
  if (m.n) m.area = m.scissor[0];  // (mutant: the render area = the first rect)
#endif
  m.ok = true;
  return m;
}
// The sample kind of a band-checked F2-E frame: 1 the oracle; with bit 32 c1 / c2 / c4 in turn (c4 = kind 5: the band
// T1 replaced by a magenta clear of the same rects - dropping it was blind on static content, where the stale 823
// equals the fresh one - so the legacy band reads magenta and O-F2 must see it in the band).
// (F2-E under foveation) `fov`: T4 may be foveated this frame (gta4_quest_vrs_post's T4 bit hints T4's scope): the
// controls cycle c1 / c2 / c4 / c5 (kind 6: O-F2's replay A without the rate map, N1F2V).
// (F2-E form A) `band`: the frame's gta4_quest_n1_f2_band bits (N1Frame::f2_band): non-zero adds c6 (kind 7: the merged
// scope's last draw dropped, N1F2C6Side picks the band T1 / band T4 scope) as the cycle's last control.
inline uint8_t N1F2EdgeSampleKind(uint64_t live_count, uint32_t n, bool oracle, bool neg, uint32_t& ctl_next,
                                  bool fov = false, uint32_t band = 0) {
  if (!oracle || !n || live_count % n) return 0;
  if (!neg) return 1;
  const bool c6 = (band & kN1F2BandMergeMask) != 0;
  const uint32_t len = 3u + (fov ? 1u : 0u) + (c6 ? 1u : 0u);
  const uint32_t k = ctl_next % len;
  ++ctl_next;
  if (c6 && k == len - 1) return 7;
  return k == 3 ? uint8_t(6) : k == 2 ? uint8_t(5) : uint8_t(2 + k);
}
// (F2-E form A, c6) which merged scope a kind-7 sample cuts: the band T1's (kN1F2BandMergeT1) or the band T4's
// (kN1F2BandMergeT4); with both bits in turn (`next` counts the c6 samples); 0 without a merged form.
inline uint8_t N1F2C6Side(uint32_t band, uint32_t& next) {
  band &= kN1F2BandMergeMask;
  if (!band) return 0;
  if (band != kN1F2BandMergeMask) return uint8_t(band);
  return uint8_t(next++ % 2 ? kN1F2BandMergeT4 : kN1F2BandMergeT1);
}
// (F2-E form A, PGO) the band T1 loop count RecordResolveConversion's scope-per-rect loop runs to: today's rect count, 0
// when the merged form recorded the band (N1F2BandT1Merged). The call stands unconditionally at the head of the old
// branch, so the function's CFG is unchanged (its IR PGO profile stays applicable; quest/ndp/tests/c0_pgo_check.py).
inline uint32_t N1F2BandT1LegacyCount(bool merged, uint32_t n) { return merged ? 0u : n; }
// The cvar: bit 1 the edge-exact path (implies the strict judge), bit 2 the strict judge alone (O-F2 on today's F2).
inline constexpr uint32_t kN1F2EdgeOn = 1u, kN1F2EdgeStrict = 2u;
inline bool N1F2EdgeStrictJudge(uint32_t cvar) { return (cvar & (kN1F2EdgeOn | kN1F2EdgeStrict)) != 0; }

// ---- F2C: F2 (bit 4) together with TAA DIRECT ----
// F2C mutants (quest/n1/tests/run_n1_f2c_tests.sh): -DN1_F2C_MUTANT=<n>.
#ifndef N1_F2C_MUTANT
#define N1_F2C_MUTANT 0
#endif
// gta4_quest_n1_f2_taa (latched with gta4_quest_n1): 1 (default) = TAA DIRECT may take T4 on an F2 frame (its band
// passes then draw into P); 0 = the kill switch: F2 refuses TAA DIRECT (gpu7-f2n's rule, the stock FULL 35 + blit).
// The bits TAA DIRECT accepts besides S0 + TAIL when coexistence is on: F2 and F2's own oracle / control / census bits
// (the O-F2 laps run gta4_quest_n1 23 / 55 / 15 - without them the device oracle could never see TAA DIRECT on F2
// frames). Without F2 the rule is today's exactly: only 3 (S0 + TAIL), so n1 19 (an O-TAIL lap) stays refused.
inline constexpr uint32_t kN1TaaDirectBase = kN1S0 | kN1Tail;
inline constexpr uint32_t kN1TaaDirectF2Extra = kN1F2 | kN1Census | kN1Oracle | kN1Neg;
// TAA DIRECT's N1 condition (the T4 hook's staging gate, its tail_only argument and the windowed resolve's area check).
inline bool N1TaaDirectBits(uint32_t bits, bool coexist) {
  if (bits == kN1TaaDirectBase) return true;
#if N1_F2C_MUTANT == 2
  coexist = true;  // (mutant 2: the kill switch ignored)
#endif
  if (!coexist || !(bits & kN1F2)) return false;
  return (bits & kN1TaaDirectBase) == kN1TaaDirectBase &&
         (bits & ~(kN1TaaDirectBase | kN1TaaDirectF2Extra)) == 0;
}
// Where V's F2-E band passes (and the oracle's live image) go on an F2 frame.
//   kN1BtE: TAA DIRECT did not take this frame's T4 - E, as before;
//   kN1BtP: TAA DIRECT staged T4 into P (T4 wrote P, TAA reads P) and P is still staged for E, the same size, a view
//           and the RGBA8 format - the band into P, the oracle's live image = P;
//   kN1BtFallback: T4 went to P but the state at V does not match - fail closed (N1F2FallbackOf below: T4's output
//           into THIS frame's E where that is exact, else F2 latched off) and the band into E as today (never a blind
//           draw into P).
inline constexpr uint8_t kN1BtE = 0, kN1BtP = 1, kN1BtFallback = 2;
struct N1F2PFacts {
  bool staged_t4 = false;   // TAA DIRECT staged this F2 frame's T4 (N1Frame::f2_taa_p)
  bool staged_now = false;  // TaaEyeGpu::staged at V (nothing recovered / dropped it since)
  bool dest_e = false;      // TaaEyeGpu::dest == this frame's E
  bool p_view = false;      // P's view and its twin exist
  bool size_ok = false;     // P's size == T4's redirected target's
  bool format_ok = false;   // T4's target format is RGBA8 (P's)
};
inline uint8_t N1F2BandTargetOf(const N1F2PFacts& f) {
  if (!f.staged_t4) return kN1BtE;
#if N1_F2C_MUTANT == 1
  return kN1BtE;  // (mutant 1: the band stays on E while T4 / TAA use P)
#endif
  if (f.staged_now && f.dest_e && f.p_view && f.size_ok && f.format_ok) return kN1BtP;
  return kN1BtFallback;
}
// what V does on a kN1BtFallback frame. TaaEyeRecover copies P into TaaEyeGpu::dest - right only when dest is this
// frame's E; it never may write another image.
//   kN1FbRecoverE:  P still staged for this E: TaaEyeRecover (P -> E, unstaged; TAA takes the stock path on E) - exact;
//   kN1FbRetargetE: P still staged but for another dest: P -> this frame's E directly (TaaEyeRecover with E as the
//                   target, P and E the same size and RGBA8), dest never written - exact for the frame; F2 latched off
//                   (the state is inconsistent: N1State::f2_failed until gta4_quest_n1 changes);
//   kN1FbInE:       P no longer staged and dest is this E: whoever unstaged it copied T4's output into E already - no
//                   copy, the band into E - exact;
//   kN1FbLost:      no exact way to put T4's output into this E (unstaged into another image, or a size / format
//                   mismatch): no copy, F2 latched off at once (at most this frame shows a wrong picture; the T4 hook
//                   checks size / format / dest itself when it stages, so this needs a state change between T4 and V).
inline constexpr uint8_t kN1FbRecoverE = 0, kN1FbRetargetE = 1, kN1FbInE = 2, kN1FbLost = 3;
inline uint8_t N1F2FallbackOf(const N1F2PFacts& f) {
#if N1_F2C_MUTANT == 4
  if (f.staged_now) return kN1FbRecoverE;  // (mutant 4: recover into dest whatever dest is)
#endif
  if (f.staged_now) return f.dest_e ? kN1FbRecoverE : (f.size_ok && f.format_ok ? kN1FbRetargetE : kN1FbLost);
  return f.dest_e ? kN1FbInE : kN1FbLost;
}
inline bool N1F2FallbackLatchesOff(uint8_t fb) { return fb == kN1FbRetargetE || fb == kN1FbLost; }
// the T4 hook marks an F2 frame "T4 in P" only when ITS TaaEyeStage call staged P (not staged before the call, staged
// after) - a P left staged by anything earlier is not this frame's T4.
inline bool N1F2StagedHere(bool staged_before, bool staged_after) {
#if N1_F2C_MUTANT == 5
  return staged_after;  // (mutant 5: any staged P counts)
#endif
  return !staged_before && staged_after;
}
// The O-F2 live-image compare (E vs B, E vs A) reads P on a kN1BtP frame (what TAA reads), else E.
inline bool N1F2LiveImageIsP(uint8_t band_target) {
#if N1_F2C_MUTANT == 3
  return false;  // (mutant 3: the oracle keeps reading E)
#endif
  return band_target == kN1BtP;
}

}  // namespace quest_n1
