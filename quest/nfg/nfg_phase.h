// N0 "Ceilings and gates": the pure vocabulary of the Native Frame Graph (NFG) - phases, pass observations, phase
// contracts, the ceiling bits of debug.gta4.nfg_ceiling (merged with the debug.gta4.pd_ceiling), the verdict reasons
// of the classifier, the arm validity rule ("an arm without its counter is INVALID", the absent-pass negative
// control) and the per-frame GPU time trip.
//
// N0 only measures: shipped frames do not change. Every ceiling bit is default 0, and a frame with a ceiling bit set
// is deliberately WRONG on screen (a pass is skipped or replaced to bound what the native renderer can win). Nobody
// wears the headset on a ceiling arm; every log line of an engaged arm says "picture=wrong(ceiling)".
//
// Pure header: std only (host test quest/nfg/tests/nfg_phase_test.cpp). Included at global scope (tests) and inside
// namespace rex::graphics::gta4_native (graphics_system.cpp via quest/nfg/nfg_cvars.inc); every function is inline.
// Only std headers graphics_system.cpp includes before its quest .inc files are used here.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace quest_nfg {

// ---- ceiling bits (debug.gta4.nfg_ceiling; spec 8 "nfg_ceiling.inc") ---------------------------------------------
// Each bit SKIPS (or, 1024, REPLACES) the GPU work of emulation passes on both eyes (the stereo tape drops the scopes
// and transfers recorded while the bit's guard is armed, so the right-eye replay skips the same passes through the
// same points). Barriers / layout transitions and the renderer's bookkeeping stay: only the GPU work goes.
inline constexpr uint32_t kCeilT7Xr1 = 1u;        // T7 present 813->885 + XR-1 colour blit (AppSW depth copy stays)
inline constexpr uint32_t kCeilT1 = 2u;           // T1 813->823 (the composite's 823; T4 reads last frame's)
inline constexpr uint32_t kCeilP1P2 = 4u;         // P1 packed depth alias 805->806 + P2 resolve-convert 526->807
inline constexpr uint32_t kCeilP8X2 = 8u;         // P8 depth handoff -> d810 + X2 depth resolve d810->822
inline constexpr uint32_t kCeilP13 = 16u;         // P13 materialize 528->813 + EMPTY / resolve clears (eye targets)
inline constexpr uint32_t kCeilAtlasTail = 32u;   // atlas tail: 0->13 depth copy, smartblit -> R32F c14, 14->15
inline constexpr uint32_t kCeilT3Blur = 64u;      // T3 bloom / DoF blur draws at eye/4, /8, /16 (360/180/90)
inline constexpr uint32_t kCeilLamps = 128u;      // lamp marks (vs1/2/4/5) + volumes (vs3/6) + lamp contributions
inline constexpr uint32_t kCeilL2 = 256u;         // l2: sun / moon globals ps0..ps3
inline constexpr uint32_t kCeilFog = 512u;        // S3 fog (rage_postfx_e2 fog draw reading 822 / 823)
inline constexpr uint32_t kCeilAtlasNullFs = 1024u;  // REPLACE: opaque atlas casters without a fragment stage
// N3 narrow ceilings: exact upper bounds of N3's parts.
inline constexpr uint32_t kCeilAtlasCore = 2048u;   // "atlas2": R0 0->13 + smartblit + R1 14->15 only (the clears
                                                    // stay): bounds A2 (night) and A1's SB + R1 (hold frames)
inline constexpr uint32_t kCeilBlur = 4096u;        // "blur": bloom B1 blurX + X1 + B2 blurY + X2 only (the roles of
                                                    // NdBloomFindRoles; c851 / luminance stay): bounds C2
// N1 step 0 (the spec's 2048 / 4096 were taken by N3):
inline constexpr uint32_t kCeilXr1Only = 8192u;    // "xr1": the XR-1 colour blits only (T7 recorded; AppSW depth stays)
inline constexpr uint32_t kCeilT7Only = 16384u;    // "t7": T7 only (813 -> 885 not drawn; XR-1 copies the stale 885)
// N2 step 0b (N2 owns bits 1<<15 / 1<<16, N1 bits 1<<13 / 1<<14): "pregclr" = the eye-size clears,
// resolve-clears and materializations at or before the G-buffer (the EMPTY G-buffer); value 16 (kCeilP13, bit
// index 4) keeps only the post-G ones.
inline constexpr uint32_t kCeilPreGClear = 1u << 15;
// Bit index 16 (value 65536) stays RESERVED for N2 (name "n2b16"). N5 step 0 widened NfgAction::bit to 32 bits and put
// index 16 into the tables, but kCeilKnown masks it out explicitly: debug.gta4.nfg_ceiling=65536 still parses to 0.
inline constexpr uint32_t kCeilN2Reserved = 1u << 16;
// The clean light measurement arms.
//   17 lampsx (131072): the CLEAN lamp arm. In the Light phase only the lamp pairs N5-L can take are skipped: the
//      contributions (light family, VS vs3, PS family in gta4_quest_n5_ceil_fam, default 0x08 = ps6) and the PS-less
//      draw directly before each (VS vs1 / vs4). S1 (vs7), other PS-less draws, ps7 / ps10, the shadowed vs2 / vs5 /
//      vs6 pairs and (by default) ps14 stay. Arm 128 skipped all of them: it is not a clean ceiling.
//   18 emis (262144): Light-phase draws whose PS is in the emissive list (kN5EmissivePs[] + gta4_quest_n5_emis_ps)
//      that write no depth, enable no stencil and do not sample 805. An empty list REFUSES the arm. This is the
//      emissives' WHOLE cost, pixels included; EM only saves per-draw overhead (gates EM on emis_link_pf).
//   19 sunx2 (524288): the upper price of one more full-screen sun-weight draw in M1. A role bit on the Light-phase
//      sun-family draws; the old-path draw emission issues its vkCmdDraw* a SECOND time with the same bound state (no
//      loop-index re-run). With gta4_quest_m28_light_const 2 on both arms it is the lower price (a constant colour).
inline constexpr uint32_t kCeilLampsX = 1u << 17;
inline constexpr uint32_t kCeilEmis = 1u << 18;
inline constexpr uint32_t kCeilSunX2 = 1u << 19;
inline constexpr uint32_t kCeilN5 = kCeilLampsX | kCeilEmis | kCeilSunX2;
// 20 p2only (1048576) = P2 alone (the resolve-convert 526 -> 807 of the P1P2 role; P1 stays). With bit 1 (t1) it is a
// CLEAN ceiling (kCeilClean): the other modules (N1 S0 / TAIL, N2 MAT / HDR, N3, N5, NDP live-G, TAA direct) stay
// latched beside it, so the arm differs from the default ONLY by the skipped copy (any other bit still refuses them
// all, as before).
inline constexpr uint32_t kCeilP2Only = 1u << 20;
inline constexpr uint32_t kCeilClean = kCeilT1 | kCeilP2Only;
// The ceiling bits that refuse the other modules (want & ~kCeilClean; 0 = no ceiling or a clean one).
inline constexpr uint32_t CeilDirty(uint32_t bits) {
#if defined(M56_MUTANT) && M56_MUTANT == 6
  return bits;
#else
  return bits & ~kCeilClean;
#endif
}
// NfgLatch: the shared GPU-time trip (NfgTrip: N0's ceiling, N1 and N3 feed and trip on it) restarts its median when
// the ceiling property changes - only when the DIRTY part changes: a clean arm only removes copies (no frame gets
// slower) and N1 / N3 stay latched beside it, so a flip between none / t1 / p2only keeps their trip history. The
// ceiling's own tripped / refused latches are cleared on every change as before.
inline constexpr bool CeilTripReset(uint32_t old_want, uint32_t new_want) {
  return CeilDirty(old_want) != CeilDirty(new_want);
}
inline constexpr uint32_t kCeilBitCount = 21;  // indices 0..20 (13 / 14 = N1, 15 / 16 = N2, 17..19 = N5)
inline constexpr uint32_t kCeilKnown = ((1u << kCeilBitCount) - 1u) & ~kCeilN2Reserved;
// "all emulation" (spec 7 N0 kill rule, 8 Session A arm 127): bits 1..64. Since N2 step 0b arm 127 no longer skips
// the pre-G eye clears (now 32768) and does skip X2 (8): Session A continuity = 127 | 32768 (n0_summary 32895).
inline constexpr uint32_t kCeilAllEmulation = 127u;
// The bits whose engagement is decided per command by the frame plan (draw skips / role-planned commands).
inline constexpr uint32_t kCeilPlanned = kCeilT1 | kCeilP1P2 | kCeilP8X2 | kCeilP13 | kCeilAtlasTail | kCeilT3Blur |
                                         kCeilLamps | kCeilL2 | kCeilFog | kCeilAtlasCore | kCeilBlur |
                                         kCeilPreGClear | kCeilLampsX | kCeilEmis | kCeilSunX2
#if !defined(M56_MUTANT) || M56_MUTANT != 14
                                         | kCeilP2Only
#endif
    ;

inline constexpr const char* kCeilNames[kCeilBitCount] = {
    "t7xr1", "t1",   "p1p2", "p8x2", "p13clr", "atlas",   "t3blur", "lamps",  "l2sun", "fog",
    "nullfs", "atlas2", "blur", "xr1", "t7",     "pregclr", "n2b16",  "lampsx", "emis",  "sunx2", "p2only"};
// The skipped[...] header of the GTA4NFG ceiling line (the python NAMES list the same 21 names).
inline constexpr const char* kCeilNamesCsv =
    "t7xr1,t1,p1p2,p8x2,p13clr,atlas,t3blur,lamps,l2sun,fog,nullfs,atlas2,blur,xr1,t7,pregclr,n2b16,lampsx,emis,sunx2,"
    "p2only";
inline const char* CeilName(uint32_t bit_index) { return bit_index < kCeilBitCount ? kCeilNames[bit_index] : "?"; }
inline uint32_t CeilIndex(uint32_t bit) {
  for (uint32_t i = 0; i < kCeilBitCount; ++i)
    if (bit == (1u << i)) return i;
  return kCeilBitCount;
}

// The property text -> bits: decimal or 0x hex; empty / unparsable / negative -> 0. Unknown bits are dropped.
inline uint32_t ParseCeiling(const char* text) {
  if (!text || !*text) return 0;
  while (*text == ' ') ++text;
  if (*text == '-') return 0;
  char* end = nullptr;
  const unsigned long v = std::strtoul(text, &end, 0);
  if (end == text) return 0;
  return uint32_t(v) & kCeilKnown;
}
// debug.gta4.pd_ceiling (never built before N0) folded into the one number set. N1 step 0 remaps it to the real
// meaning: pd 1 (T7) -> nfg 16384 "t7", pd 2 (XR-1 colour) -> nfg 8192 "xr1", pd 4
// (T1) -> nfg 2 (N0 mapped pd 1|2 -> nfg 1). One property, one number set: the pd value is only an alias (the latch
// logs "pd_ceiling alias") and is OR-ed into the nfg bits.
inline uint32_t MergePdCeiling(uint32_t nfg_bits, uint32_t pd_bits) {
  uint32_t out = nfg_bits & kCeilKnown;
  if (pd_bits & 1u) out |= kCeilT7Only;
  if (pd_bits & 2u) out |= kCeilXr1Only;
  if (pd_bits & 4u) out |= kCeilT1;
  return out;
}
// The ceiling bits whose arm drops T7 (RecordPresent's NfgGuard) / the XR-1 colour blits (quest_xr).
inline constexpr uint32_t kCeilT7Any = kCeilT7Xr1 | kCeilT7Only;
inline constexpr uint32_t kCeilXr1Any = kCeilT7Xr1 | kCeilXr1Only;
// The guard's attribution bit (one bit: drops are counted once, under it): bit 1 when set, else 16384.
inline uint32_t T7GuardBit(uint32_t ceiling_bits) {
  return (ceiling_bits & kCeilT7Xr1) ? kCeilT7Xr1 : (ceiling_bits & kCeilT7Only);
}

// ---- phases (spec 8 nfg_phase.h) ------------------------------------------------------------------------------
enum NfgPhase : uint8_t {
  kPhShadowSun = 0,
  kPhShadowLamp,
  kPhWaterTex,
  kPhReflEnv,
  kPhReflWater,
  kPhReflMirror,
  kPhGBuffer,
  kPhGbPost,
  kPhLight,
  kPhFog,
  kPhForward,
  kPhPostChain,
  kPhComposite,
  kPhTaa,
  kPhHud,
  kPhPresent,
  kPhUnknown,
  kPhCount
};
inline constexpr const char* kPhaseNames[kPhCount] = {
    "ShadowSun", "ShadowLamp", "WaterTex", "ReflEnv", "ReflWater", "ReflMirror", "GBuffer", "GbPost", "Light",
    "Fog",       "Forward",    "PostChain", "Composite", "Taa",    "Hud",        "Present", "Unknown"};
inline const char* PhaseName(uint32_t p) { return p < kPhCount ? kPhaseNames[p] : "?"; }

// One observed pass (a run of consecutive commands of one phase on the same colour-0 / depth target): what the
// planner sees of today's frame. formats[] are the Xenos-side format codes of the scope table (37 RGBA8, 97 RGBA16F,
// 100 R32F, 130 D32S8; 0 = unknown: the NdCmdLite records carry no formats, the census leaves them 0).
struct NfgPassObs {
  uint8_t phase = kPhUnknown;
  uint32_t target_ids[4] = {0, 0, 0, 0};  // colour 0..2 handle, depth handle
  uint16_t formats[4] = {0, 0, 0, 0};
  uint32_t w = 0, h = 0;
  uint8_t load_ops = 0;  // bit i: target i is loaded (an earlier pass in the frame wrote it); census only
  uint32_t draws = 0, resolves = 0, clears = 0;
  uint32_t first = 0, last = 0;  // command index range
};

// What a phase may read / write once NFG owns the frame (spec 4 "Roles and images per eye"); the census checks
// today's frame against it (size class and attachment shape), a mismatch counts as a contract miss of that phase.
enum NfgSize : uint8_t { kSzAny = 0, kSzEye, kSzHalf, kSzQuarterOrLess, kSzAtlas, kSzSmall };
struct NfgContract {
  uint8_t phase;
  uint8_t size;        // NfgSize of colour 0 (or depth for depth-only phases)
  uint8_t colours;     // attached colour targets (0xFF = any)
  bool depth;          // a depth-stencil attachment is expected
  const char* writes;  // the NFG role(s) it writes (documentation, census line)
};
inline constexpr NfgContract kContracts[] = {
    {kPhShadowSun, kSzAtlas, 0xFF, false, "atlas-D32 (+ smartblit c14)"},
    {kPhShadowLamp, kSzSmall, 0, true, "lamp-atlas"},
    {kPhWaterTex, kSzSmall, 1, false, "water-tex"},
    {kPhReflEnv, kSzSmall, 0xFF, false, "refl-env"},
    {kPhReflWater, kSzSmall, 0xFF, false, "refl-water"},
    {kPhReflMirror, kSzAny, 0xFF, false, "refl-mirror"},
    {kPhGBuffer, kSzEye, 3, true, "GB0..GB2+DS"},
    {kPhGbPost, kSzEye, 0xFF, false, "GB2(P11)+MAT"},
    {kPhLight, kSzEye, 0xFF, true, "HDR(+CS; marks: CS only)"},
    {kPhFog, kSzEye, 1, false, "HDR"},
    {kPhForward, kSzEye, 1, true, "HDR"},
    {kPhPostChain, kSzQuarterOrLess, 1, false, "pyramid"},
    {kPhComposite, kSzEye, 1, false, "EYE"},
    {kPhTaa, kSzEye, 1, false, "EYE"},
    {kPhHud, kSzEye, 0xFF, false, "EYE"},
    {kPhPresent, kSzEye, 1, false, "ring"},
};
inline const NfgContract* ContractOf(uint8_t phase) {
  for (const NfgContract& c : kContracts)
    if (c.phase == phase) return &c;
  return nullptr;
}
inline uint8_t SizeClass(uint32_t w, uint32_t h, uint32_t eye_w, uint32_t eye_h) {
  if (!w || !h) return kSzAny;
  if (eye_w && w == eye_w && h == eye_h) return kSzEye;
  if (eye_w && (w == eye_w / 2 || w == (eye_w + 1) / 2) && (h == eye_h / 2 || h == (eye_h + 1) / 2)) return kSzHalf;
  if (w >= 1024 && w == h) return kSzAtlas;
  if (eye_w && w * 4 <= eye_w + 3 && h * 4 <= eye_h + 3 && w * 4 * 3 >= eye_w) return kSzQuarterOrLess;
  return kSzSmall;
}
inline bool ContractHolds(const NfgPassObs& o, uint32_t eye_w, uint32_t eye_h, uint8_t colours, bool depth) {
  const NfgContract* c = ContractOf(o.phase);
  if (!c) return true;
  const uint8_t sz = SizeClass(o.w, o.h, eye_w, eye_h);
  if (c->size == kSzQuarterOrLess) {
    if (sz != kSzQuarterOrLess && sz != kSzSmall && sz != kSzHalf) return false;
  } else if (c->size != kSzAny && c->size != kSzSmall && sz != c->size) {
    return false;
  }
  if (c->colours != 0xFF && colours != c->colours) return false;
  if (c->depth && !depth) return false;
  return true;
}

// ---- verdict reasons (spec 8 nfg_phase_logic.h) ----------------------------------------------------------------
enum NfgReason : uint8_t {
  kRsOk = 0,
  kRsCutsceneTarget,
  kRsUnknownResolve,
  kRsExtra813Read,
  kRsFrontbufferDebt,
  kRsMirror,
  kRsPhone,
  kRsPause,
  kRsWholeEye,
  kRsCount
};
inline constexpr const char* kReasonNames[kRsCount] = {
    "ok", "cutscene_target", "unknown_resolve", "extra_813_read", "frontbuffer_debt", "mirror", "phone", "pause",
    "whole_eye"};
inline const char* ReasonName(uint32_t r) { return r < kRsCount ? kReasonNames[r] : "?"; }

// ---- lazy readers (spec 8 census): the surfaces whose producers N1/N2 make lazy ----------------------------------
enum NfgLazy : uint8_t { kLz806 = 0, kLz807, kLzD810, kLz822, kLz823, kLz849, kLz868, kLz885, kLzCount };
inline constexpr const char* kLazyNames[kLzCount] = {"806", "807", "d810", "822", "823", "849", "868", "885"};

// ---- arm validity ("An arm without its counter is INVALID"; negative controls) ---------------------------
// skipped[i]: the engaged counter of bit i over the run (frames where its guard dropped GPU work / draws skipped /
// pipelines replaced). present[i]: the census saw the bit's pass in the scene (>= 1 frame), -1 = unknown.
enum NfgArmVerdict : uint8_t { kArmValid = 0, kArmInvalidNoCounter, kArmInvalidAbsentPassSkipped, kArmBase };
inline const char* ArmVerdictName(uint8_t v) {
  switch (v) {
    case kArmValid: return "VALID";
    case kArmInvalidNoCounter: return "INVALID(no-counter)";
    case kArmInvalidAbsentPassSkipped: return "INVALID(absent-pass-skipped)";
    case kArmBase: return "BASE";
    default: return "?";
  }
}
// The arm (bits) is VALID iff every declared bit whose pass is present has skipped > 0, and every declared bit whose
// pass is known absent has skipped == 0 (the negative control: a counter that counts without its pass is broken).
// A declared bit whose pass is absent with 0 skips is fine (that bit bounds nothing in this scene).
inline NfgArmVerdict JudgeArm(uint32_t bits, const uint64_t skipped[kCeilBitCount], const int8_t present[kCeilBitCount]) {
  if (!(bits & kCeilKnown)) return kArmBase;
  bool any = false;
  for (uint32_t i = 0; i < kCeilBitCount; ++i) {
    if (!(bits >> i & 1u)) continue;
    if (present[i] == 0) {
      if (skipped[i]) return kArmInvalidAbsentPassSkipped;
      continue;
    }
    if (!skipped[i]) return kArmInvalidNoCounter;
    any = true;
  }
  return any ? kArmValid : kArmInvalidNoCounter;
}

// ---- the per-frame GPU time trip (spec 8 Safety) -----------------------------------------------------------------
// A frame over 2x the median of the recent frames, 3 frames in a row, drops the ceiling bits ("nfg trip"). The median
// is over the last kTripWindow samples taken before the run of over-budget frames (an over-budget frame does not move
// the median); below kTripMinSamples nothing trips. An absolute floor (abs_ms, default 200 ms: a 2.6 s GPU frame
// rebooted the Quest 3 once) trips at once. A relative trip also needs the frame over floor_ms (default 60 ms, about 2x
// the slowest normal frame): loading screens run at a median of ~0 ms GPU, and without the floor the first 0.16 ms
// frame or the load -> game step tripped every arm before the drive.
struct NfgTrip {
  static constexpr uint32_t kTripWindow = 31, kTripMinSamples = 15, kTripRun = 3;
  double floor_ms = 60.0;
  std::array<double, kTripWindow> ring{};
  uint32_t n = 0, head = 0, over_run = 0;
  double abs_ms = 200.0;
  double last_median = 0.0;
  void Reset() { n = head = over_run = 0; last_median = 0.0; }
  double Median() const {
    if (!n) return 0.0;
    std::array<double, kTripWindow> v{};
    for (uint32_t i = 0; i < n; ++i) v[i] = ring[i];
    std::sort(v.begin(), v.begin() + n);
    return n & 1u ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
  }
  // true: trip now (the caller drops the bits and logs "nfg trip").
  bool Feed(double ms) {
    if (!(ms >= 0.0)) return false;  // NaN / negative: no sample
    if (ms >= abs_ms) {
      over_run = kTripRun;
      return true;
    }
    if (n >= kTripMinSamples) {
      last_median = Median();
      if (ms > 2.0 * last_median && ms > floor_ms) {
        if (++over_run >= kTripRun) return true;
        return false;
      }
    }
    over_run = 0;
    ring[head] = ms;
    head = (head + 1) % kTripWindow;
    if (n < kTripWindow) ++n;
    return false;
  }
};

// ---- small text helpers (log lines) -------------------------------------------------------------------------------
inline std::string BitsText(uint32_t bits) {
  if (!bits) return "0";
  std::string s;
  for (uint32_t i = 0; i < kCeilBitCount; ++i) {
    if (!(bits >> i & 1u)) continue;
    if (!s.empty()) s += '|';
    s += kCeilNames[i];
  }
  return s;
}

}  // namespace quest_nfg
