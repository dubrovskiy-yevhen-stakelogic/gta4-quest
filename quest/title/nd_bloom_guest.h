// Bloom off mode 3 (gta4_quest_bloom_off 3): the game takes its OWN no-bloom branch. The pure decisions of the title
// side; std only: included by glue/rexglue-sdk-main/gta4-recomp/src/gta4_presentation_hooks.cpp (Android) and by the
// host test quest/deferred/tests/nd_bloom_guest_tests.cpp (which also checks every address below against the generated
// routine, gta4_recomp.15.cpp).
//
// WHY. Mode 1 (default) zeroes only the composite's bloom term: the blur passes still run (0 ms saved). Mode 2 (host
// role recognition) never recognises a frame on the headset. The guest post-fx is ONE routine, sub_822CFC00
// (GTACompositePostFx body, called once per frame by sub_822D1710), issuing every pass through sub_822CF300(postfx,
// target, technique, pass). Its bloom blur passes 6 (lr 0x822D06AC) and 7 (lr 0x822D0768) run only when
//     r26 = !(rec[160] < C)    (lfs f0,160(r29); lfs f27,-4904(r11) = C at 0x820BECD8; fcmpu; bge)
// where rec = postfx + render_index * 240 (render_index = the word at 0x82B307A4, lwz r29,4036(r25)) and rec[160] is
// the timecycle's BloomIntensity, which the routine also uploads as the composite's ToneMapParams.z (B = max(bloom *
// Exposure - threshold, 0) * z: nd_bloom_off_logic.h). FusionFix's PREF_BLOOM off does the same thing: intensity 0.
//
// WHAT MODE 3 DOES, per call of sub_822CFC00 (Decide):
//   kNatural  rec[160] < C already: retail skips the blurs by itself; nothing is written.
//   kGuest    0 < C: rec[160] := 0.0f for the call, restored right after it (only when the slot still holds our 0:
//             a writer in between wins - counted restore_lost). The game skips passes 6 and 7 (and the constant uploads
//             between them) and uploads z = 0. With z = 0 and r26 = 0, loc_822D0BB0 may switch the final pass to
//             28 / 29 (r27 = 18, when r27 == 0 and rec[280] < C) - a composite variant mode 1 never draws (its PS is
//             not one of the overrides 7756 / 5D2A: no host bloom-off / DoF / TAIL coverage). PinFinalPass maps it
//             back to 10 / 11, the pass retail would have drawn with the original intensity (r26 = 1 -> r27 not 18).
//   kLrSkip   C <= 0 (or NaN): 0 does not take the branch. rec[160] := 0.0f anyway (z = 0 in every composite variant)
//             and the hook on sub_822CF300 returns at once for the two blur call sites (the helper is balanced:
//             device Lock / effect begin / quad / end / Unlock; nothing after the calls reads their result).
//   kRefuse   a span check failed (no postfx, an index > 8, unmapped page): the original routine, untouched.
// The host keeps mode 1 for 3 (NdBloomHostMode, nd_bloom_off_logic.h): the composite's bloom term is also dropped by
// the key bit, so a stale / inf bloom texel cannot leak (the composite still binds T869, last written on a frame that
// ran the blurs).
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_bloom_guest {

inline constexpr uint32_t kMode = 3;                     // gta4_quest_bloom_off 3
inline constexpr uint32_t kRoutine = 0x822CFC00;         // the post-fx routine (G15:3913)
inline constexpr uint32_t kRenderIndexGlobal = 0x82B307A4;  // lis r11,-32077 ; addi r25,r11,-2080 ; lwz r29,4036(r25)
inline constexpr uint32_t kRecordStride = 240;           // mulli r10,r29,240 ; add r29,r10,r31
inline constexpr uint32_t kMaxRecordIndex = 8;           // (gta4_native_hooks.cpp kMaximumEnvironmentalContextIndex)
inline constexpr uint32_t kIntensityOffset = 160;        // lfs f0,160(r29) (also ToneMapParams.z: lfs f12,160(r29))
inline constexpr uint32_t kThresholdAddress = 0x820BECD8;  // lis r11,-32244 ; lfs f27,-4904(r11)
inline constexpr uint32_t kBlurXCaller = 0x822D06AC;     // pass 6 (B1 + X1 at the host)
inline constexpr uint32_t kBlurYCaller = 0x822D0768;     // pass 7 (B2 + X2); also the retail skip's target
inline constexpr uint32_t kCompositeCaller = 0x822D0C48; // the final pass (r4 = 0; policy::kCompositeCaller)
inline constexpr uint32_t kNoBloomShift = 18;            // loc_822D0BB0: li r27,18 -> pass 28 / 29
inline constexpr uint32_t kLineFrames = 300;             // a GTA4ND line every 300 post-fx frames (~8 s at 36)
inline constexpr uint32_t kQueryEvery = 8;               // the cvar is read through the registry every 8th frame

enum class Action : uint8_t { kRefuse = 0, kNatural, kGuest, kLrSkip };

struct Plan {
  Action action = Action::kRefuse;
  bool write = false;        // store write_bits into rec[160] for the call
  uint32_t write_bits = 0;   // 0.0f
};

inline float FloatOf(uint32_t bits) { return std::bit_cast<float>(bits); }

// Retail's test (fcmpu ; bge): the blurs run unless intensity < threshold (NaN: they run).
inline bool RetailRunsBlur(float intensity, float threshold) { return !(intensity < threshold); }

inline Plan Decide(bool spans_ok, uint32_t intensity_bits, uint32_t threshold_bits) {
  if (!spans_ok) return {};
  const float intensity = FloatOf(intensity_bits), threshold = FloatOf(threshold_bits);
  if (!RetailRunsBlur(intensity, threshold)) return {Action::kNatural, false, 0};
  const uint32_t zero = std::bit_cast<uint32_t>(0.0f);
  return {RetailRunsBlur(0.0f, threshold) ? Action::kLrSkip : Action::kGuest, true, zero};
}

inline bool IsBlurCaller(uint32_t lr) { return lr == kBlurXCaller || lr == kBlurYCaller; }

// The hook on sub_822CF300: skip this call (only the two blur call sites, only in kLrSkip).
inline bool SkipCall(Action action, uint32_t lr) { return action == Action::kLrSkip && IsBlurCaller(lr); }

// The final pass: 28 / 29 exist only because the hook forced r26 = 0 -> back to retail's 10 / 11.
inline uint32_t PinFinalPass(Action action, uint32_t lr, uint32_t target, uint32_t pass) {
  if (action != Action::kGuest || lr != kCompositeCaller || target != 0) return pass;
  return pass == kNoBloomShift + 10 || pass == kNoBloomShift + 11 ? pass - kNoBloomShift : pass;
}

// Restore rec[160] only while it still holds what the hook wrote.
inline bool RestoreAllowed(uint32_t now_bits, uint32_t written_bits) { return now_bits == written_bits; }

// One post-fx frame (the sub_822CF300 hook fills the call counters).
struct Frame {
  Action action = Action::kRefuse;
  uint32_t blur_issued = 0, blur_skipped = 0, pinned = 0;
};

// A report window (the GTA4ND line). Engagement: guest + lrskip + natural == frames, blur_issued == 0.
struct Counters {
  uint64_t frames = 0, guest = 0, lrskip = 0, natural = 0, refused = 0;
  uint64_t blur_issued = 0, blur_skipped = 0, pinned = 0, restore_lost = 0;
};

inline void Account(Counters& c, const Frame& f, bool restore_lost) {
  ++c.frames;
  switch (f.action) {
    case Action::kGuest: ++c.guest; break;
    case Action::kLrSkip: ++c.lrskip; break;
    case Action::kNatural: ++c.natural; break;
    default: ++c.refused; break;
  }
  c.blur_issued += f.blur_issued;
  c.blur_skipped += f.blur_skipped;
  c.pinned += f.pinned;
  c.restore_lost += restore_lost ? 1u : 0u;
}

// "bloom-guest mode=3 frames=300 guest=300 natural=0 lrskip=0 refused=0 blur_issued=0 blur_skipped=0
//  blur_issued_pf=0.00 blur_skipped_pf=0.00 pinned=0 restore_lost=0 thr=.. int=.. idx=0 why=window"
inline std::string Line(const Counters& c, float threshold, float last_intensity, uint32_t index, const char* why) {
  const double per = c.frames ? 1.0 / double(c.frames) : 0.0;
  char buf[384];
  std::snprintf(buf, sizeof(buf),
                "bloom-guest mode=3 frames=%llu guest=%llu natural=%llu lrskip=%llu refused=%llu blur_issued=%llu "
                "blur_skipped=%llu blur_issued_pf=%.2f blur_skipped_pf=%.2f pinned=%llu restore_lost=%llu thr=%g "
                "int=%g idx=%u why=%s",
                (unsigned long long)c.frames, (unsigned long long)c.guest, (unsigned long long)c.natural,
                (unsigned long long)c.lrskip, (unsigned long long)c.refused, (unsigned long long)c.blur_issued,
                (unsigned long long)c.blur_skipped, double(c.blur_issued) * per, double(c.blur_skipped) * per,
                (unsigned long long)c.pinned, (unsigned long long)c.restore_lost, double(threshold),
                double(last_intensity), index, why);
  return buf;
}

}  // namespace quest_bloom_guest
