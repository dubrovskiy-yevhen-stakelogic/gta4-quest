// N3 "Shared + post chain": the pure part.
//   * the bits of gta4_quest_n3 and the latch's refusals (N3Latch);
//   * A2, the night constant-tail hold: the facts at R0 and the decision (N3NightFacts / N3DecideNight);
//   * the smartblit's CPU reference N3SbRef (shadowsmartblit_ps9 1FCA44F2E9A03443, from its SPIR-V) for the O-SB
//     identity probe A0;
//   * the oracle tallies (PASS / FAIL / VACUOUS), the A1 hold-frame counters, the B0 caster census entry and gate;
//   * small text helpers of the GTA4NFG n3 line.
//
// N3 default: 2 (A1); gta4_quest_n3 = 0 leaves every frame as before N3 (each hook is one relaxed load / byte test).
// Bits:
//   1   A0 + B0 + C0 probes (count only; never in fps runs)
//   2   A1: OR-ed with gta4_quest_thold_sbr in TholdBeforePrepare (T-hold hold frames plan no R1 swap; SH1 T5(b)
//       then drops the smartblit and R1)
//   4   A2: the night constant-tail hold (R0 dropped through SH1's no-claim path when the night chain is provably
//       constant; SB / R1 then go through T5(b) as on a hold frame)
//   16  B1 EFT null-FS casters      -- NOT BUILT: gated on B0 (expected closed); the latch refuses it ("not-built")
//   32  C1 T2 compute               -- NOT BUILT: optional, gated on a trace (T2 overhead >= 0.1 ms) or C3
//   64  C2 blur skip: gta4_quest_bloom_off 1 runs as mode 2 (the bloom-only blur passes are not recorded on windowed
//       frames; NdBloomFindRoles' s850 refusal stays for every sub-reason until C0's proof exists)
//   128 C3 luminance compute        -- NOT BUILT: gated on C0 (unidentified PS, 867 state)
//
// Pure header: std only. Included at global scope (host test quest/nfg/tests/n3_test.cpp) and inside namespace
// rex::graphics::gta4_native (graphics_system.cpp via quest/nfg/n3_cvars.inc). Every function is inline.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace quest_n3 {

// ---- bits ----------------------------------------------------------------------------------------------------------
inline constexpr uint32_t kN3Probe = 1u;   // A0 + B0 + C0 probes
inline constexpr uint32_t kN3A1 = 2u;      // hold-frame SB + R1 skip (T-hold T2)
inline constexpr uint32_t kN3A2 = 4u;      // night constant-tail hold
inline constexpr uint32_t kN3B1 = 16u;     // EFT null-FS casters (not built)
inline constexpr uint32_t kN3C1 = 32u;     // T2 in compute (not built)
inline constexpr uint32_t kN3C2 = 64u;     // blur skip (bloom-off mode 2 semantics)
inline constexpr uint32_t kN3C3 = 128u;    // luminance in compute (not built)
inline constexpr uint32_t kN3Known = kN3Probe | kN3A1 | kN3A2 | kN3B1 | kN3C1 | kN3C2 | kN3C3;
inline constexpr uint32_t kN3Built = kN3Probe | kN3A1 | kN3A2 | kN3C2;
// The bits that change what the GPU runs (the trip guards them; the probe bit only adds readbacks on sample frames).
inline constexpr uint32_t kN3Work = kN3A1 | kN3A2 | kN3B1 | kN3C1 | kN3C2 | kN3C3;

inline std::string N3BitsText(uint32_t bits) {
  static constexpr std::pair<uint32_t, const char*> kNames[] = {{kN3Probe, "probe"}, {kN3A1, "a1"}, {kN3A2, "a2"},
                                                                {kN3B1, "b1"},       {kN3C1, "c1"}, {kN3C2, "c2"},
                                                                {kN3C3, "c3"}};
  if (!bits) return "0";
  std::string s;
  for (const auto& [b, n] : kNames) {
    if (!(bits & b)) continue;
    if (!s.empty()) s += '|';
    s += n;
  }
  if (bits & ~kN3Known) s += s.empty() ? "unknown" : "|unknown";
  return s;
}

// ---- the latch (once per present) ---------------------------------------------------------------------------------
// Refusals (section 8c N3 "Refusals"): a refused bit is dropped for the frame and named in the line.
enum N3Refuse : uint8_t {
  kRfCeiling = 0,  // debug.gta4.nfg_ceiling != 0: a ceiling arm owns the frame (and its trip)
  kRfNoTs,         // no frame timestamps on the queue family: no GPU work without its trip
  kRfThold,        // gta4_quest_thold 0 (A1, A2: the hold / night verdict comes from the T-hold record)
  kRfNdSh,         // gta4_quest_nd_sh bit 1 off (A1, A2: T5(b) is the drop path)
  kRfBloomOff,     // gta4_quest_bloom_off 0 (C2: B = 0 is the exactness premise of the blur skip)
  kRfNotBuilt,     // B1 / C1 / C3: gated on device data (B0 / trace / C0), not built in this commit
  kRfTrip,         // the per-frame GPU time trip fired: every bit off until the cvar changes
  kRfOracle,       // an oracle of the part said FAIL: that part off until the cvar changes
  kRfUnknown,      // bits outside kN3Known
  kRfCount
};
inline constexpr const char* kRefuseNames[kRfCount] = {"ceiling", "no_ts",   "thold", "nd_sh",  "bloom_off",
                                                       "not_built", "trip", "oracle", "unknown"};

struct N3LatchIn {
  uint32_t cvar = 0;        // gta4_quest_n3
  uint32_t ceiling = 0;     // the latched debug.gta4.nfg_ceiling bits (after the pd alias)
  bool timestamps = true;   // the trip's query pool exists (NfgTripInit)
  uint32_t thold = 0;       // gta4_quest_thold
  uint32_t nd_sh = 0;       // gta4_quest_nd_sh
  uint32_t bloom_off = 0;   // gta4_quest_bloom_off
  uint32_t tripped = 0;     // bits the trip dropped (until the cvar changes)
  uint32_t oracle_off = 0;  // bits an oracle FAIL dropped (until the cvar changes)
};
struct N3LatchOut {
  uint32_t bits = 0;                       // what this frame runs with
  std::array<uint32_t, kRfCount> refused{};  // bits refused per reason
  uint32_t RefusedAll() const {
    uint32_t m = 0;
    for (uint32_t r : refused) m |= r;
    return m;
  }
};
inline N3LatchOut N3Latch(const N3LatchIn& in) {
  N3LatchOut o;
  uint32_t want = in.cvar;
  const auto refuse = [&](N3Refuse why, uint32_t bits) {
    bits &= want;
    if (!bits) return;
    o.refused[why] |= bits;
    want &= ~bits;
  };
  refuse(kRfUnknown, ~kN3Known);
  if (!want) return o;
  refuse(kRfCeiling, in.ceiling ? ~0u : 0u);
  refuse(kRfTrip, in.tripped ? ~0u : 0u);
  refuse(kRfNotBuilt, kN3Known & ~kN3Built);
  // (every bit: the probe bit adds readbacks on its sample frames, a GPU pass too - nothing runs without the trip)
  refuse(kRfNoTs, in.timestamps ? 0u : kN3Known);
  refuse(kRfThold, in.thold ? 0u : (kN3A1 | kN3A2));
  refuse(kRfNdSh, (in.nd_sh & 1u) ? 0u : (kN3A1 | kN3A2));
  refuse(kRfBloomOff, in.bloom_off ? 0u : kN3C2);
  refuse(kRfOracle, in.oracle_off);
  o.bits = want;
  return o;
}
// gta4_quest_n3_c2_addrword (0 / 1) relaxes step 5's `addrword` sub-reason of the bloom role search
// (quest/deferred/nd_bloom_off_logic.h NdBloomFindRolesC2) only while C2 is latched (bits = n3_bits_ after the latch's
// refusals); any other value or C2 off: the role search as before.
inline bool N3C2AddrwordOn(uint32_t latched_bits, uint32_t cvar) { return (latched_bits & kN3C2) != 0 && cvar == 1; }

// ---- A2: the night constant-tail hold -------------------------------------------------------------------------------
// At night (the T-hold verdict kNight) the title drops the shadow draws only; the recorder keeps the leading clear of
// d0, R0 (d0 -> 13, depth aspect), the separate post-R0 kClear of d0 (headset form, r0_flags 0x14), SB and R1 every
// frame on a cleared d0. Once the night chain is provably constant, R0 is not recorded (SH1's kNdShtDrop: no content
// claim, 13's generation unchanged) and the frame goes through T5(b) as a hold frame (SB + R1 dropped when 15 provably
// holds SB(13, key)).
// Proof of the R0 drop: 13 holds what the last RECORDED R0 wrote, and nothing wrote 13 since (t13_writes unchanged,
// the same image). That R0 read a d0 that was cleared to the same depth / stencil by a full clear with nothing written
// into d0 between the clear and R0 (no caster, no stencil quad, no other d0 write), with the same R0 command (flags,
// rects, formats, destination fetch words: the whole ResolveCommand hashed). This frame's R0 would read the same d0
// bits through the same copy: 13 would get the same bits. (A depth-aspect resolve copy is deterministic; stencil is not
// copied, gta4_quest_depth_copy_stencil false.) If T5(b) then refuses (key, swap planned, ...), SB and R1 run and read
// a 13 that holds the bits R0 would have written: still exact.
// The leading clear and the post-R0 kClear stay (the title's; d0's EDRAM base is shared with c14).
struct N3NightFacts {
  bool night = false;         // the frame's T-hold verdict is kNight and the recorder's shadows_off is set
  bool chain = false;         // the night seed recognized R0 (source = the remembered d0, destination = 13)
  uint32_t window_draws = 0;  // draws into d0 before R0 (casters, stencil quads): must be 0
  bool d0_touched = false;    // another write of d0 after the leading clear (a resolve-clear, a materialization ...)
  bool leading_clear = false; // a full depth + stencil clear of d0 recorded before R0 (not dropped)
  bool r0_clear_flag = false; // R0 carries its own d0 clear (flags bit 9, the flow form): refused (r0clear)
  bool last_night = false;    // the last recorded R0 was a night R0 with these facts (the first night frame runs)
  bool clear_equal = false;   // the leading clear's values / rect / flags equal that R0's
  bool key_equal = false;     // this R0's command hash equals that R0's
  bool t13_untouched = false; // no write of 13 since that R0 (t13_writes), and 13 is the same image
  bool sample = false;        // the O-SB kNight oracle samples this frame: R0 runs, 13 is captured around it
  // EXACT-R0-RENAME (quest/rr, gta4_quest_rr bit 1): this R0 has a planned depth rename (PlanResolveSwap moved 13's
  // descriptors to d0's image before this decision): it must be recorded, a hold is refused (why `rename`)
  bool rename = false;
};
enum class N3NightWhy : uint8_t {
  kHold = 0,   // R0 not recorded
  kNotNight,
  kNoChain,
  kDraws,
  kD0,
  kNoClear,
  kR0Clear,
  kFirst,
  kClear,
  kKey,
  kWrites,
  kSample,
  kRename,  // EXACT-R0-RENAME: a hold refused because R0 is a planned rename (R0 recorded; exact)
  kCount
};
inline constexpr const char* kNightWhyNames[size_t(N3NightWhy::kCount)] = {
    "hold", "notnight", "nochain", "draws", "d0", "noclear", "r0clear", "first", "clear", "key", "writes", "sample",
    "rename"};
inline const char* N3NightWhyName(N3NightWhy w) {
  const size_t i = size_t(w);
  return i < size_t(N3NightWhy::kCount) ? kNightWhyNames[i] : "?";
}
inline N3NightWhy N3DecideNight(const N3NightFacts& f) {
  if (!f.night) return N3NightWhy::kNotNight;
  if (!f.chain) return N3NightWhy::kNoChain;
  if (f.window_draws) return N3NightWhy::kDraws;
  if (f.d0_touched) return N3NightWhy::kD0;
  if (!f.leading_clear) return N3NightWhy::kNoClear;
  if (f.r0_clear_flag) return N3NightWhy::kR0Clear;
  if (!f.last_night) return N3NightWhy::kFirst;
  if (!f.clear_equal) return N3NightWhy::kClear;
  if (!f.key_equal) return N3NightWhy::kKey;
  if (!f.t13_untouched) return N3NightWhy::kWrites;
  if (f.sample) return N3NightWhy::kSample;
  if (f.rename) return N3NightWhy::kRename;
  return N3NightWhy::kHold;
}
// What a RECORDED night R0 leaves as the reference of the next frames (N3NightFacts::last_night etc.): only an R0
// whose own facts were constant-eligible (no draws, no other d0 write, a full leading clear, no R0 clear flag).
inline bool N3NightRefEligible(const N3NightFacts& f) {
  return f.night && f.chain && !f.window_draws && !f.d0_touched && f.leading_clear && !f.r0_clear_flag;
}
// The night R1 swap refusal. TholdBeforePrepare must decide before PrepareFrameTextures whether R1 may be a planned
// swap, i.e. before this frame's N3DecideNight. Refusing it on every kNight frame turned R1 into a COPY (~0.1-0.22 ms)
// on the first night frame, on every refused frame (unstable clear / key, d0 touched) and on T5(b) refusals - more
// than R0's saving. So the swap is refused only when this frame is predicted to hold: a valid night reference exists
// and the previous night frame held, was sampled, was the first night frame (it left the reference) or re-recorded R0
// after a write of 13. After a clear / key / d0 refusal R1 keeps today's swap for one frame (a hold on that frame is
// still exact: T5(b) refuses kSwapPlanned and SB + R1 run). last_why = 0xFF: no night frame before.
inline bool N3PredictNightHold(bool ref_valid, uint8_t last_why) {
  if (!ref_valid) return false;
  switch (N3NightWhy(last_why)) {
    case N3NightWhy::kHold:
    case N3NightWhy::kSample:
    case N3NightWhy::kFirst:
    case N3NightWhy::kWrites:
    case N3NightWhy::kRename:  // (the rename re-recorded R0 on a frame that would have held: hold again next)
      return true;
    default:
      return false;
  }
}

// 64-bit mix (the same finalizer as NdShtMix).
inline constexpr uint64_t N3Mix(uint64_t hash, uint64_t value) {
  uint64_t x = hash ^ (value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x ? x : 1;
}
inline uint64_t N3HashBytes(const void* data, size_t n, uint64_t seed = 0x4E33ull) {
  uint64_t h = seed;
  const uint8_t* p = static_cast<const uint8_t*>(data);
  size_t i = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    h = N3Mix(h, w);
  }
  uint64_t tail = 0;
  for (size_t k = 0; i < n; ++i, ++k) tail |= uint64_t(p[i]) << (8 * k);
  return N3Mix(h, tail ^ (uint64_t(n) << 56));
}

// ---- A0: the smartblit's CPU reference -----------------------------------------------------------------------------
// shadowsmartblit_ps9 1FCA44F2E9A03443 (the late one adds no math):
//   w  = 13 sampled at uv (stage 0, LOD bias c47.x)                      d
//   xy = FTZ(uv) * 2 + (-1.0007812976837158203125)                       (FTZ: uv with a zero exponent field -> 0)
//   z  = NMax(|x|, |y|)
//   x = 1 - z; y = 1 - w z = clamp(1 / x, -FLT_MAX, FLT_MAX); x = z + z out = y * x (all four channels; c14 is R32F:
//   out.x)
// It is a per-texel faceted normalisation, not a copy: 15 != 13 (the section 7 kill rule of "atlas D32 view" holds).
// With uv = (i + 0.5) / W at texel centres: x ~ i / 640 - 1 for W = 1280 (up to fp32 rounding of 1/1280 and of the
// constant), so the border texel i = 0 (or j = 0) has z ~ 1 and 1 / x explodes there. At z == 1 exactly (N3SbMath):
// 1 / 0 = +inf -> clamp -> FLT_MAX, FLT_MAX + FLT_MAX = +inf: out = inf, or y * inf with y = 0 (d = 1) = NaN on the
// device (IEEE OpFMul). The guest (Xenos) multiply has 0 * x = 0: kSbXenos gives 0 there and maps NaN to 0.
// [A] the interpolated uv equals (i + 0.5) / W exactly at the texel centre and stage 13 is point-sampled there (A0 logs
// the sampler key); A0 measures both on the device.
enum N3SbMode : uint8_t { kSbSpirv = 0, kSbXenos = 1 };
inline float N3Ftz2(float uv) {
  uint32_t b;
  std::memcpy(&b, &uv, 4);
  return (b & 0x7F800000u) == 0 ? 0.0f : uv * 2.0f;
}
inline float N3NMax(float a, float b) {  // GLSL.std.450 NMax: a NaN operand yields the other one
  if (std::isnan(a)) return b;
  if (std::isnan(b)) return a;
  return a > b ? a : b;
}
// The math after the coordinate step (p = the per-axis facet coordinate in [-1, 1]).
inline float N3SbMath(float d, float px, float py, N3SbMode mode = kSbSpirv) {
  const float z = N3NMax(std::fabs(px), std::fabs(py));
  volatile float x = 1.0f - z;
  volatile float y = 1.0f - d;
  float r = 1.0f / float(x);
  constexpr float kMax = std::numeric_limits<float>::max();
  if (!std::isnan(r)) r = r < -kMax ? -kMax : r > kMax ? kMax : r;
  volatile float x2 = r + r;
  if (mode == kSbXenos) {
    if (float(y) == 0.0f || float(x2) == 0.0f) return 0.0f;
    const float out = float(y) * float(x2);
    return std::isnan(out) ? 0.0f : out;
  }
  return float(y) * float(x2);
}
inline float N3SbRefUv(float d, float u, float v, N3SbMode mode = kSbSpirv) {
  volatile float px = N3Ftz2(u) + -1.0007812976837158203125f;
  volatile float py = N3Ftz2(v) + -1.0007812976837158203125f;
  return N3SbMath(d, float(px), float(py), mode);
}
// Texel (i, j) of a w x h target (the rect covers the whole target).
inline float N3SbRef(float d, uint32_t i, uint32_t j, uint32_t w = 1280, uint32_t h = 1280, N3SbMode mode = kSbSpirv) {
  const float u = (float(i) + 0.5f) / float(w);
  const float v = (float(j) + 0.5f) / float(h);
  return N3SbRefUv(d, u, v, mode);
}
inline uint32_t N3Bits(float f) {
  uint32_t b;
  std::memcpy(&b, &f, 4);
  return b;
}
inline float N3Float(uint32_t b) {
  float f;
  std::memcpy(&f, &b, 4);
  return f;
}
// Raw-bit equality with every NaN equal to every NaN (the GPU's NaN payload is not specified).
inline bool N3SameR32(uint32_t a, uint32_t b) {
  const bool na = (a & 0x7F800000u) == 0x7F800000u && (a & 0x7FFFFFu);
  const bool nb = (b & 0x7F800000u) == 0x7F800000u && (b & 0x7FFFFFu);
  return na || nb ? na && nb : a == b;
}
// A depth texel of 13 as a float: D32 (raw float bits) or D24 (24-bit unorm in the low bits of a 4-byte texel).
inline float N3DepthOf(uint32_t raw, bool d24) {
  return d24 ? float(double(raw & 0xFFFFFFu) / 16777215.0) : N3Float(raw);
}

// The O-SB identity compare: a (13, w x h, 4 B/texel raw) vs b (15, R32F). Counts texels whose bits differ (the
// identity question), the max relative difference over finite pairs, and the reference check on n_ref texels
// spread over the image (a fixed stride, the borders included).
struct N3SbIdent {
  uint64_t px = 0, diff = 0;
  double max_rel = 0.0;
  uint32_t ref_n = 0, ref_bad = 0, ref_bad_xenos = 0;
  int32_t first_bad_i = -1, first_bad_j = -1;
  uint32_t first_bad_got = 0, first_bad_want = 0;
  double DiffShare() const { return px ? double(diff) / double(px) : 0.0; }
};
inline N3SbIdent N3CompareSbIdent(const uint8_t* t13, const uint8_t* t15, uint32_t w, uint32_t h, size_t pitch13,
                                  size_t pitch15, bool d24, uint32_t n_ref = 64) {
  N3SbIdent o;
  for (uint32_t j = 0; j < h; ++j) {
    for (uint32_t i = 0; i < w; ++i) {
      uint32_t a, b;
      std::memcpy(&a, t13 + j * pitch13 + i * 4, 4);
      std::memcpy(&b, t15 + j * pitch15 + i * 4, 4);
      ++o.px;
      const float fa = N3DepthOf(a, d24);
      if (!N3SameR32(N3Bits(fa), b)) {
        ++o.diff;
        const float fb = N3Float(b);
        if (std::isfinite(fa) && std::isfinite(fb)) {
          const double den = std::max(std::fabs(double(fa)), 1e-30);
          o.max_rel = std::max(o.max_rel, std::fabs(double(fb) - double(fa)) / den);
        }
      }
    }
  }
  if (!w || !h || !n_ref) return o;
  // n_ref texels: the 4 corners, the 4 edge midpoints, the rest on a diagonal-ish lattice.
  std::vector<std::pair<uint32_t, uint32_t>> pts = {{0, 0},         {w - 1, 0},     {0, h - 1},     {w - 1, h - 1},
                                                    {w / 2, 0},     {0, h / 2},     {w - 1, h / 2}, {w / 2, h - 1}};
  for (uint32_t k = 0; pts.size() < n_ref; ++k)
    pts.emplace_back((k * 2654435761u + 17u) % w, (k * 40503u + 101u) % h);
  for (const auto& [i, j] : pts) {
    uint32_t a, b;
    std::memcpy(&a, t13 + j * pitch13 + i * 4, 4);
    std::memcpy(&b, t15 + j * pitch15 + i * 4, 4);
    const float d = N3DepthOf(a, d24);
    const uint32_t want = N3Bits(N3SbRef(d, i, j, w, h, kSbSpirv));
    const uint32_t want_x = N3Bits(N3SbRef(d, i, j, w, h, kSbXenos));
    ++o.ref_n;
    if (!N3SameR32(want, b)) {
      ++o.ref_bad;
      if (o.first_bad_i < 0) {
        o.first_bad_i = int32_t(i);
        o.first_bad_j = int32_t(j);
        o.first_bad_got = b;
        o.first_bad_want = want;
      }
    }
    if (!N3SameR32(want_x, b)) ++o.ref_bad_xenos;
  }
  return o;
}

// Raw 4-byte compare of two captures (the A2 oracle: 13 before / after R0).
struct N3RawDiff {
  uint64_t px = 0, diff = 0;
  int32_t first_x = -1, first_y = -1;
};
// mask: the defined bits of a texel (a D24 depth-aspect copy leaves the top 8 bits undefined: 0x00FFFFFF).
inline N3RawDiff N3CompareRaw32(const uint8_t* a, const uint8_t* b, uint32_t w, uint32_t h, size_t pitch,
                                uint32_t mask = 0xFFFFFFFFu) {
  N3RawDiff d;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      ++d.px;
      uint32_t va, vb;
      std::memcpy(&va, a + y * pitch + x * 4, 4);
      std::memcpy(&vb, b + y * pitch + x * 4, 4);
      if ((va ^ vb) & mask) {
        if (!d.diff) {
          d.first_x = int32_t(x);
          d.first_y = int32_t(y);
        }
        ++d.diff;
      }
    }
  return d;
}

// ---- oracle tallies ---------------------------------------------------------------------------------------------
// A part's oracle over a log window: PASS = >= 1 sample and every sample EXACT; FAIL = any DIFF; VACUOUS = 0 samples.
// A negative-control run inverts it: every sample must DIFF (neg_ok); a sample that is EXACT under the control is
// BLIND (the oracle cannot see) and fails the part.
struct N3Oracle {
  uint64_t n = 0, exact = 0, diff = 0, neg_ok = 0, blind = 0, skipped = 0;
  void Note(bool neg, bool equal) {
    ++n;
    if (neg) {
      if (equal) ++blind;
      else ++neg_ok;
    } else {
      if (equal) ++exact;
      else ++diff;
    }
  }
  const char* Verdict() const {
    if (!n) return "VACUOUS";
    if (diff || blind) return "FAIL";
    return "PASS";
  }
};

// ---- A1: the hold-frame counters -------------------------------------------------------------------------------------
// Per T-hold part with a hold verdict (NdShtEndFrame): did T5(b) drop SB + R1, and if not, why; was R1 recorded as a
// COPY (the new cost of A1: on a hold frame without the planned swap a refused T5(b) records R1 as a copy, ~0.1-0.22
// ms, where the base path would have swapped); the seed (armed without SB's signature = seed_miss).
struct N3A1Frame {
  bool hold = false, redraw = false, night = false;
  bool sb_dropped = false, r1_copy = false, r1_swap = false;
  bool seed_armed = false, seed_fired = false;
  uint8_t tail_why = 0;  // NdShtTailWhy of the frame
  bool hold_m12 = false;  // a hold by SH1's own rule only (no T-hold kHold record): A1 does not change it
};
struct N3A1Counts {
  static constexpr uint32_t kWhy = 17;  // NdShtTailWhy::kCount (checked by a static_assert in n3_cvars.inc)
  uint64_t frames = 0, hold = 0, hold_m12 = 0, redraw = 0, night = 0, skip = 0, r1_copy_hold = 0,
           r1_copy_redraw = 0, r1_swap_redraw = 0, seeded = 0, seed_miss = 0;
  std::array<uint64_t, kWhy> refuse{};
  // hold = T-hold kHold frames (A1's swap refusal applies: the gates' denominator); only holds counted apart.
  void Note(const N3A1Frame& f) {
    ++frames;
    if (f.night) ++night;
    if (f.hold_m12) ++hold_m12;
    if (f.redraw) {
      ++redraw;
      if (f.r1_copy) ++r1_copy_redraw;
      if (f.r1_swap) ++r1_swap_redraw;
    }
    if (!f.hold) return;
    ++hold;
    if (f.sb_dropped) ++skip;
    else if (f.tail_why < kWhy) ++refuse[f.tail_why];
    if (f.r1_copy) ++r1_copy_hold;
    if (f.seed_armed) ++(f.seed_fired ? seeded : seed_miss);
  }
};
// The A1 validity gates on hold frames (run_validate n3 mirrors them on the line).
struct N3A1Gate {
  bool ok = true;
  double skip_share = 0.0, r1_copy_share = 0.0;
};
inline N3A1Gate N3JudgeA1(const N3A1Counts& c) {
  N3A1Gate g;
  if (!c.hold) return g;
  g.skip_share = double(c.skip) / double(c.hold);
  g.r1_copy_share = double(c.r1_copy_hold) / double(c.hold);
  g.ok = g.skip_share >= 0.9 && g.r1_copy_share <= 0.05 && c.seed_miss == 0;
  return g;
}

// ---- B0: the caster census ------------------------------------------------------------------------------------------
// One PS caster hash in the atlas (draws into an atlas-shaped colourless target). B1's eligible set: a pixel shader,
// no alpha test / alpha-to-coverage requested (alpha-tested draws bind the LATE module, which never declares EFT:
// registration rejects a late module with EFT), and the stock colourless module of the draw's variant (0 / 2) is
// EFT-depth-only (nfg_spirv_pure.h SpirvFsEftDepthOnly).
struct N3Caster {
  uint64_t ps = 0;
  uint64_t draws = 0, indices = 0, alpha = 0, a2c = 0, eligible = 0;
  uint8_t eft_mask = 0;   // NativeShader::nfg_fs_eft (bit i = colourless module i EFT-depth-only)
  uint16_t scan = 0;      // NativeShader::n3_fs_scan (4 bits per module: eft, depth write, side effect, kill)
};
inline bool N3CasterEligible(bool has_ps, bool alpha_test, bool a2c, uint8_t eft_mask, uint32_t variant) {
  return has_ps && !alpha_test && !a2c && variant < 4 && (eft_mask >> variant & 1u);
}
// B0: build B1 only if eligible PS-caster draws carry >= 0.05 ms per frame in the trough AND >= 80 % of the PS-caster
// draws are eligible. ms_per_frame < 0 = unknown (no trace yet): not open.
inline bool N3B0GateOpen(uint64_t eligible_draws, uint64_t ps_draws, double eligible_ms_per_frame) {
  if (!ps_draws || eligible_ms_per_frame < 0.0) return false;
  return eligible_ms_per_frame >= 0.05 && double(eligible_draws) >= 0.8 * double(ps_draws);
}

// ---- text helpers -----------------------------------------------------------------------------------------------------
inline std::string N3Hex(uint64_t v) {
  static const char* d = "0123456789ABCDEF";
  std::string s(16, '0');
  for (int i = 15; i >= 0; --i, v >>= 4) s[size_t(i)] = d[v & 15u];
  return s;
}

}  // namespace quest_n3
