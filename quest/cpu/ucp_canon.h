// The std-only part of the UCP canonicalization (gta4_quest_ucp_canon). Renderer glue: quest/cpu/ucp_canon.inc
// (cvar, latches, hooks, the GTA4CPU ucp line). Host test: quest/cpu/tests/ucp_canon_tests.cpp (bash
// quest/cpu/tests/run_ucp_canon_tests.sh).
//
// WHAT. GTA IV sets a camera-dependent user clip plane mid-frame (the water reflection pass) and the device shadow
// keeps it (ClipPlane0, device offsets 10272..10284) after the pass turns UCP off again. Every later draw of that
// frame and of the next one decodes the stale plane into NativeFixedFunctionState::clip_plane_bits, so the
// fixed-state id, the memo signature, the shared-constant key and bytes change although nothing that is drawn
// can depend on them (E4 v3: ~55 % of draws get a fresh fixed id only through the plane words).
//
// WHY IT IS EXACT. The renderer takes the enable mask only from the packed clip-control word (device 10564,
// PA_CL_CLIP_CNTL bits 0-5), in the same decode and from the same snapshot as the plane. With that mask 0:
//   - no VkPipeline / SPIR-V variant depends on the plane or the mask (GetOrCreatePipeline only rejects on the
//     mask; NativePipelineKey and the recipe carry neither);
//   - every VS writes clipDistance only under `if (g_ClipPlaneEnabled)` (XenosRecomp generator; the overrides
//     vs_bink / clouds_vs0 / deferred_lighting_vs7_smooth / rage_postfx_fog_vs) with an output zeroed before,
//     and g_ClipPlaneEnabled (shared constants 0x240) = (mask & 1) != 0 = 0;
//   so the plane value never reaches a pixel and replacing it with +0.0 x4 is bit-identical output.
// Condition: the WHOLE mask (bits 0-5) is 0 (bits 1-5 are rejected today anyway; never touch their inputs).
// Never: mask != 0 (the VS reads the plane), the clip-control word itself (bits 16 / 17 / 19 go to the pipeline),
// the raw device snapshot (guest memory), the dirty bits.
//
// WHERE (the only two places, both on the producer under command_capture_mutex_):
//   CanonDecoded  DecodeFixedFunctionState's result -> everything that reads command.fixed_function_state is
//                 canonical: captured / recorded / memo hashes, pipeline memo signature and caches, P4b key.fixed,
//                 the shared key AND the shared bytes (FillNativeSharedConstants reads the command, not the key),
//                 R113 R8, ND A-full cores, the draw digest, E4;
//   CanonRaw      QuestLeanReadFixedRaw's 38 raw words (word 2 = clip control, words 6..9 = the plane, guest
//                 byte order) -> fixed_raw / O8, the lean mode 1 and mode 2 fixed keys.
// The cvar is latched once per producer frame (the captured Present), so a decode and the raw key of one frame
// always agree (mode 1 stores the decoded state under the raw key).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace quest_ucp {

inline constexpr uint32_t kEnableMask = 0x3Fu;       // PA_CL_CLIP_CNTL UCP_ENA_0..5 (== kNativeUserClipPlaneEnableMask)
inline constexpr uint32_t kRawClipControlWord = 2;   // QuestLeanReadFixedRaw word order
inline constexpr uint32_t kRawPlaneWord = 6;         // words 6..9 = ClipPlane0 x y z w
inline constexpr uint32_t kRawWordCount = 38;        // kQuestLeanFixedWordCount
inline constexpr uint32_t kPlaneWords = 4;
inline constexpr size_t kSharedPlaneOffset = 0x230;    // NativeSharedConstants::clip_plane (g_ClipPlane)
inline constexpr size_t kSharedEnabledOffset = 0x240;  // NativeSharedConstants::clip_plane_enabled (4-byte bool load)
inline constexpr uint32_t kSharedPlaneReg = 0x23;      // 16-byte register of the plane
inline constexpr uint32_t kSharedEnabledReg = 0x24;    // 16-byte register of the enable flag
inline constexpr uint32_t kSharedPlaneGroup = 0x230 / 64;  // 64-byte group (SpirvConstantRange) of the plane

inline uint32_t Bswap32(uint32_t v) {
  return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
inline bool PlaneNonZero(const uint32_t* p) { return (p[0] | p[1] | p[2] | p[3]) != 0; }
inline bool PlaneEqual(const uint32_t* a, const uint32_t* b) {
  return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

// A decoded fixed state (host-order words; any type with user_clip_plane_enable_mask and clip_plane_bits).
// Returns true when it replaced a non-zero plane (-0.0 counts: its bits are not 0).
template <typename State>
inline bool CanonDecoded(State& state) {
  if (state.user_clip_plane_enable_mask & kEnableMask) return false;
  const bool nonzero = PlaneNonZero(state.clip_plane_bits.data());
  state.clip_plane_bits = {};
  return nonzero;
}

// The lean raw words (guest byte order, as copied from the device shadow). Returns true when it zeroed a non-zero
// plane. The mask is read from the clip-control word itself (byte-swapped), never from a decoded copy.
inline bool CanonRaw(uint32_t* raw) {
  if (Bswap32(raw[kRawClipControlWord]) & kEnableMask) return false;
  const bool nonzero = PlaneNonZero(raw + kRawPlaneWord);
  for (uint32_t i = 0; i < kPlaneWords; ++i) raw[kRawPlaneWord + i] = 0;
  return nonzero;
}

// Two shared-constant blocks filled from the same command with the raw and the canonical fixed state (mode 2
// probe; also its negative control with a plane removed while UCP is on).
enum class SharedDiff : uint8_t {
  kEqual,      // byte-identical
  kPlaneOnly,  // differ only inside [0x230, 0x240) and the enable word is 0 in both: the exact case
  kEnabled,    // differ inside the plane window while the enable word is non-zero (a plane the VS reads)
  kOutside,    // a byte outside the plane window differs (the plane leaks into another field: NOT exact)
};
inline SharedDiff CompareShared(const uint8_t* a, const uint8_t* b, size_t size) {
  if (size < kSharedEnabledOffset + 4) return std::memcmp(a, b, size) ? SharedDiff::kOutside : SharedDiff::kEqual;
  bool window = false;
  for (size_t i = 0; i < size; ++i) {
    if (a[i] == b[i]) continue;
    if (i >= kSharedPlaneOffset && i < kSharedEnabledOffset) window = true;
    else return SharedDiff::kOutside;
  }
  if (!window) return SharedDiff::kEqual;
  uint32_t ea, eb;
  std::memcpy(&ea, a + kSharedEnabledOffset, 4);
  std::memcpy(&eb, b + kSharedEnabledOffset, 4);
  return (ea | eb) ? SharedDiff::kEnabled : SharedDiff::kPlaneOnly;
}
// A filled block as uploaded (recorder check): 0 = consistent; 1 = enable 0 but plane bytes non-zero (a
// non-canonical block reached the GPU); 2 = enable on but the plane bytes are not the state's plane words.
inline uint32_t CheckUploaded(const uint8_t* block, size_t size, const uint32_t* plane_bits) {
  if (size < kSharedEnabledOffset + 4) return 0;
  uint32_t enabled, plane[kPlaneWords];
  std::memcpy(&enabled, block + kSharedEnabledOffset, 4);
  std::memcpy(plane, block + kSharedPlaneOffset, sizeof(plane));
  if (!enabled) return PlaneNonZero(plane) ? 1u : 0u;
  return PlaneEqual(plane, plane_bits) ? 0u : 2u;
}

// CheckUploaded's 1 is a defect only for a mask-0 state: a mask of bits 1-5 alone (no bit 0) keeps its plane by
// design (not canonicalized; the pipeline rejects it) while the uploaded flag, (mask & 1), is 0.
inline bool UploadedDefect(uint32_t check, uint32_t mask) {
  if (check == 1) return (mask & kEnableMask) == 0;
  return check == 2;
}
// The mode 2 negative control (fill with the plane vs without must differ) applies only when the VS flag is on:
// mask bit 0 and a non-zero plane.
inline bool NegControlApplies(uint32_t mask, const uint32_t* plane) { return (mask & 1u) && PlaneNonZero(plane); }

// A shader module by its shared-bank reads (SpirvConstantRange of the module before the UBO rewrite:
// read_regs[2] words, a superset of the real reads -- a load at a non-constant offset sets every register its
// bounds can reach). Stage-independent: a PS that read the plane would see the canonical 0 as well.
// Limit: register 0x24 also holds alpha_threshold (0x244) and the conditional indices (0x248 / 0x24C), and a
// register read says nothing about control flow, so kGuarded is necessary, not sufficient; the source scan of the
// generator and the overrides (ucp_canon_tests part 9) is what proves the `if (g_ClipPlaneEnabled)` guard.
enum class PlaneRead : uint8_t {
  kNone,     // reads neither the plane nor the flag
  kGuarded,  // reads the plane and the flag (the generator / override pattern `if (g_ClipPlaneEnabled) ...`)
  kFlagOnly, // reads the flag only
  kNoFlag,   // reads the plane WITHOUT the flag: canonicalization would not be exact for it (must stay 0)
};
inline PlaneRead ClassifyModule(const std::array<uint64_t, 4>& shared_regs) {
  const bool plane = (shared_regs[kSharedPlaneReg / 64] >> (kSharedPlaneReg % 64)) & 1;
  const bool flag = (shared_regs[kSharedEnabledReg / 64] >> (kSharedEnabledReg % 64)) & 1;
  if (plane) return flag ? PlaneRead::kGuarded : PlaneRead::kNoFlag;
  return flag ? PlaneRead::kFlagOnly : PlaneRead::kNone;
}
// Informational: a load at a non-constant offset may reach the plane's 64-byte group (0x200..0x23F also holds
// the sampler indices' tail and the booleans, so this is usually such an indexed read, not the plane).
inline bool DynamicNearPlane(uint64_t shared_dynamic_groups) {
  return (shared_dynamic_groups >> kSharedPlaneGroup) & 1;
}

// Counters of one window. Producer ones (plain, the producer thread) and recorder / compile ones (the glue keeps
// them as cumulative atomics and passes the window's deltas).
enum Counter : uint8_t {
  // producer, modes 1 and 2
  kDec,        // DecodeFixedFunctionState calls (draws + clears; lean mode 2: fixed-table misses only)
  kMask0,      // of kDec: mask 0
  kMaskOn,     // of kDec: mask != 0 (the water reflection pass)
  kZeroed,     // of kMask0: the raw plane was non-zero and was replaced (the sticky plane)
  kKeptNz,     // of kMaskOn: a non-zero plane kept as is
  kRaw,        // QuestLeanReadFixedRaw calls
  kRawZeroed,  // of kRaw: mask 0 and non-zero plane words zeroed
  kPchRaw,     // decodes whose raw plane differs from the previous decode's raw plane
  kPchCanon,   // the same for the canonical plane
  kFixedNew,   // lean fixed-table misses (new fixed ids; mode 1 and 2 builders)
  // producer, mode 2 checks
  kDecChk,     // decodes checked: canonical == raw outside clip_plane_bits
  kDecBad,     // of kDecChk: a field other than the plane differs, or mask 0 and a plane left (must be 0)
  kKeepBad,    // mask != 0 and the plane changed (must be 0)
  kRawBad,     // raw words: mask 0 and plane words left, mask != 0 and words changed, other words changed (0)
  kShChk,      // shared-block probes of a zeroed decode (raw fill vs canonical fill), per new raw plane
  kShBad,      // of kShChk: not kPlaneOnly (must be 0)
  kShNeg,      // negative control: mask bit 0 probes (fill with the plane vs without) seen as kEnabled
  kShNegMiss,  // negative control probes that did NOT see the plane (the probe is blind; must be 0)
  // recorder, mode 2 checks (after the warm-up)
  kRecFrames,  // recorded frames checked
  kRecWarm,    // recorded frames skipped after the recorder's latch changed (in-flight frames of the old mode)
  kPipeM0,     // draw pipeline lookups with mask 0
  kPipeNz,     // of kPipeM0: a plane still non-zero (a non-canonical command reached the recorder; must be 0)
  kRecSh,      // shared blocks filled (BindCommonDrawState misses)
  kRecShNz,    // of kRecSh: mask 0 (so enable 0) and plane bytes non-zero (must be 0)
  kRecShOn,    // of kRecSh: enable on (water) -- the plane bytes must be the state's words
  kRecShOnBad, // of kRecShOn: they are not (must be 0)
  // shader compile (always counted, compile time only; the line prints totals since process start)
  kVs,         // VS modules analysed (stock early / late, overrides)
  kVsGuarded,  // of kVs: plane + flag
  kVsNoFlag,   // of kVs: plane without flag (must be 0)
  kPs,         // PS modules analysed
  kPsPlane,    // of kPs: reads the plane at all (guarded or not; informational)
  kPsNoFlag,   // of kPs: plane without flag (must be 0)
  kModDyn,     // modules with a dynamic-offset read reaching the plane's 64-byte group (informational)
  kCount
};
inline constexpr const char* kCounterNames[kCount] = {
    "dec", "mask0", "mask_on", "zeroed", "kept_nz", "raw", "raw_zeroed", "pch_raw", "pch_canon", "fixed_new",
    "dec_chk", "dec_bad", "keep_bad", "raw_bad", "sh_chk", "sh_bad", "sh_neg", "sh_neg_miss",
    "rec_frames", "rec_warm", "pipe_m0", "pipe_nz", "rec_sh", "rec_sh_nz", "rec_sh_on", "rec_sh_on_bad",
    "vs", "vs_guarded", "vs_noflag", "ps", "ps_plane", "ps_noflag", "mod_dyn"};
using Counts = std::array<uint64_t, kCount>;

// Must-be-zero counters: any non-zero one sets bad=1 on the line.
inline bool AnyBad(const Counts& c) {
  return c[kDecBad] || c[kKeepBad] || c[kRawBad] || c[kShBad] || c[kShNegMiss] || c[kPipeNz] || c[kRecShNz] ||
         c[kRecShOnBad] || c[kVsNoFlag] || c[kPsNoFlag];
}

// GTA4CPU ucp w=<serial> mode=<m> s=<seconds> frames=<producer frames> bad=<0|1> | per frame: dec .. fixed_new |
// chk: dec_chk .. sh_neg_miss | rec: rec_frames .. rec_sh_on_bad | mod: vs .. mod_dyn (totals since start).
inline std::string FormatLine(uint64_t serial, uint32_t mode, double seconds, uint64_t frames, const Counts& c,
                              const Counts& mod_total) {
  using u = unsigned long long;
  char b[256];
  std::string s;
  std::snprintf(b, sizeof(b), "GTA4CPU ucp w=%llu mode=%u s=%.1f frames=%llu bad=%d", u(serial), mode, seconds,
                u(frames), AnyBad(c) || AnyBad(mod_total) ? 1 : 0);
  s += b;
  const double f = frames ? double(frames) : 1.0;
  s += " | pf";
  for (uint32_t i = kDec; i <= kFixedNew; ++i) {
    std::snprintf(b, sizeof(b), " %s=%.1f", kCounterNames[i], double(c[i]) / f);
    s += b;
  }
  if (c[kDec]) {
    std::snprintf(b, sizeof(b), " zeroed_pct=%.1f", 100.0 * double(c[kZeroed]) / double(c[kDec]));
    s += b;
  }
  s += " | chk";
  for (uint32_t i = kDecChk; i <= kShNegMiss; ++i) {
    std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
    s += b;
  }
  s += " | rec";
  for (uint32_t i = kRecFrames; i <= kRecShOnBad; ++i) {
    std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
    s += b;
  }
  s += " | mod";
  for (uint32_t i = kVs; i <= kModDyn; ++i) {
    std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(mod_total[i]));
    s += b;
  }
  return s;
}

}  // namespace quest_ucp
