// Hooks of the native audio mix kernels (gta4_audio_native_guest.h). The guest mix thread took 38 % of a core on the
// Quest 3, most of it in seven routines of XAudio2 and the game's effects.
//   gta4_quest_audio_native        true: native versions, false: the originals (live)
//   gta4_quest_audio_native_check  true: both run on the same input, differences go to the log (live, slow)

#include <rex/hook.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "gta4_init.h"

#include <cstring>
#include <vector>

REXCVAR_DEFINE_BOOL(gta4_quest_audio_native, true, "GTA IV/Quest",
                    "Native versions of the audio mix kernels (same output as the originals)");
REXCVAR_DEFINE_BOOL(gta4_quest_audio_native_check, false, "GTA IV/Quest",
                    "Run the original and the native audio kernels on the same input and log differences. Diagnosis "
                    "only: it puts guest memory back while other threads run and can crash the game");

REXCVAR_DEFINE_BOOL(gta4_quest_audio_native_check_self, false, "GTA IV/Quest",
                    "Control of the check: the original against itself (its differences are other threads' writes)");

// The kernels need fused float and double multiply-adds with the original's rounding.
#if defined(__aarch64__) || defined(__FMA__)

#include "gta4_audio_native_guest.h"

namespace {

using gta4::audio_native::Guest;
using gta4::audio_native::Range;

struct Oracle {
  uint64_t calls = 0, fallbacks = 0, mismatches = 0, unchecked = 0;
};

// Runs the native kernel, puts the memory it may write back, runs the original and compares. The original's result stays.
// Another thread writing one of the ranges meanwhile (a parameter change) shows up as a difference once.
// Not safe for play: it can corrupt the guest heap.
// The mixer's range is as long as the larger channel count, so it can reach past a smaller buffer into the next heap block,
// and it is copied outside the mixer's lock. Only the bytes the first run changed are put back, which leaves that block alone.
template <typename Native, typename Ranges>
void Checked(PPCContext& ctx, uint8_t* base, const char* name, Oracle& oracle, Native native, PPCFunc* original,
             Ranges ranges) {
  const Guest g{ctx, base};
  Range list[136];
  const uint32_t count = ranges(g, list);
  static thread_local std::vector<uint8_t> before, after;
  size_t total = 0;
  bool plain = count != 0;
  for (uint32_t i = 0; i < count; ++i) {
    plain = plain && gta4::audio_native::Plain(list[i].address, list[i].size);
    total += list[i].size;
  }
  ++oracle.calls;
  if (!plain || total > (4u << 20)) {
    ++oracle.unchecked;
    original(ctx, base);
    return;
  }
  before.resize(total);
  after.resize(total);
  const auto each = [&](auto&& action) {
    size_t at = 0;
    for (uint32_t i = 0; i < count; at += list[i].size, ++i) action(g.Ptr(list[i].address), at, size_t(list[i].size));
  };
  each([&](uint8_t* p, size_t at, size_t size) { std::memcpy(before.data() + at, p, size); });
  const PPCContext saved = ctx;
  if (REXCVAR_GET(gta4_quest_audio_native_check_self)) {
    original(ctx, base);
  } else if (!native(ctx, base)) {
    ++oracle.fallbacks;
    original(ctx, base);
    return;
  }
  const uint32_t native_r3 = ctx.r3.u32;
  each([&](uint8_t* p, size_t at, size_t size) {
    std::memcpy(after.data() + at, p, size);
    for (size_t i = 0; i < size; ++i)
      if (after[at + i] != before[at + i]) p[i] = before[at + i];
  });
  ctx = saved;
  ctx.fpscr.setcsr(ctx.fpscr.csr);
  original(ctx, base);
  uint32_t bad_words = 0, first_address = 0, first_native = 0, first_original = 0;
  each([&](uint8_t* p, size_t at, size_t size) {
    if (!std::memcmp(after.data() + at, p, size)) return;
    for (size_t i = 0; i + 4 <= size; i += 4) {
      if (!std::memcmp(after.data() + at + i, p + i, 4)) continue;
      if (!bad_words++) {
        first_address = uint32_t(p + i - base);
        first_native = gta4::audio_native::LoadBeU32(after.data() + at + i);
        first_original = gta4::audio_native::LoadBeU32(p + i);
      }
    }
  });
  const bool r3_differs = native_r3 != ctx.r3.u32 && original != &__imp__sub_821B0310;  // (its r3 has no reader)
  if (bad_words || r3_differs) {
    ++oracle.mismatches;
    // The first 20, then at powers of two.
    if (oracle.mismatches <= 20 || !(oracle.mismatches & (oracle.mismatches - 1)))
      REXAPU_WARN(
          "audio-native {} DIFF #{} of {} calls: {} words, first {:08X} native {:08X} original {:08X}, r3 {:08X} / {:08X}",
          name, oracle.mismatches, oracle.calls, bad_words, first_address, first_native, first_original, native_r3,
          ctx.r3.u32);
  }
  if (!(oracle.calls & 0x3FFF)) {
    const auto& mix = gta4::audio_native::g_mix_stats;
    REXAPU_WARN("audio-native {} calls {} differences {} fallbacks {} unchecked {} (mix entries: zero {} constant {} ramp {})",
                name, oracle.calls, oracle.mismatches, oracle.fallbacks, oracle.unchecked, mix.zero, mix.constant,
                mix.ramp);
  }
}

}  // namespace

#define GTA4_AUDIO_NATIVE_HOOK(address, native, ranges)                                                        \
  REX_HOOK_RAW(sub_##address) {                                                                                \
    if (!REXCVAR_GET(gta4_quest_audio_native)) {                                                               \
      __imp__sub_##address(ctx, base);                                                                         \
    } else if (REXCVAR_GET(gta4_quest_audio_native_check)) [[unlikely]] {                                      \
      static Oracle oracle;                                                                                    \
      Checked(ctx, base, #native, oracle, [](PPCContext& c, uint8_t* b) { return gta4::audio_native::native(c, b); }, \
              &__imp__sub_##address, gta4::audio_native::ranges);                                              \
    } else if (!gta4::audio_native::native(ctx, base)) {                                                       \
      __imp__sub_##address(ctx, base);                                                                         \
    }                                                                                                          \
  }

GTA4_AUDIO_NATIVE_HOOK(829321A0, FilterEffect, FilterEffectRanges)
GTA4_AUDIO_NATIVE_HOOK(82936CE0, BiquadGainEffect, BiquadGainEffectRanges)
GTA4_AUDIO_NATIVE_HOOK(82934F00, LimiterEffect, LimiterEffectRanges)
GTA4_AUDIO_NATIVE_HOOK(82935BD0, ReverbEffect, ReverbEffectRanges)
GTA4_AUDIO_NATIVE_HOOK(821997F8, MixMatrix, MixMatrixRanges)
GTA4_AUDIO_NATIVE_HOOK(821B0310, ResampleMono16, ResampleMono16Ranges)

#endif
