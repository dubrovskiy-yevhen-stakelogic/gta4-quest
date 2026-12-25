// Lum native (gta4_quest_lum_native, default 0): the guest luminance pyramid of the post-fx routine sub_822CFC00
// between the half scene and the 5x5 level, replaced by two native render scopes. Pure logic, std only: included by the
// title hooks (glue/rexglue-sdk-main/gta4-recomp/src/ gta4_presentation_hooks.cpp: the decision and the skipped calls;
// gta4_native_hooks.cpp SubmitNativeResolve: the dropped resolves and the T2 tag), by the renderer side
// quest/lum/lum_native.inc (graphics_system.cpp: the passes, the O-LUM oracle, the line) and by the host tests
// quest/lum/tests/lum_native_tests.cpp.
//
// WHAT IS REPLACED (rows of nd_lum_decim.h / docs; addresses checked against gta4_recomp.15.cpp by the tests): on a
// REPLACE frame the sub_822CF300 hook returns at once for rows c, d, f, g, i, j (c851 PS_Max, c853 PS_AverageLum0, c855
// / c857 / c859 / c861 PS_AverageLum1) and SubmitNativeResolve drops the resolves into postfx+28
// (854) and +40 (858). Rows b (T2 -> 849 = postfx+12), k (pass 3, 5x5 -> 1x1 with Exposure, +52) and l (pass 4, the
// adaptation and the +56 / +64 ping-pong) stay the game's. The T2 resolve carries the tag (ResolveCommand quest_lum_*):
// the renderer, right after recording T2, draws
//   scope A: 849 (RGBA16F, W2 x H2) -> L1 (R32F, W2/8 x H2/8, the renderer's own persistent image = the 855 level):
//            per texel 16 hardware-bilinear taps at the 849 texel corners (= c853's tap), dp3 with c255 in the
//            microcode's order (b, r, g), the 853 -> 854 resolve's 2x2 mean in its order (0,0) (0,1) (1,0) (1,1), the
//            855 tap's 2x2 mean;
//   scope B: L1 -> the D3D texture of postfx+48 (R32F 5x5 = 861 / 862): per texel 64 hardware-bilinear taps of L1 at
//            the 40x40 texel centres (k + 0.5) / 40 (= c857's tap: in 90x93 texel space 2.25 k + 0.625 / 2.325 j +
//            0.6625), the 857 -> 858 resolve's mean, the 859 and 861 corner taps.
// Then the game's own pass 3 reads the 5x5 level exactly as before. Eye windows: scope A is an eye scope of >= 32 px
// and gets the window like 853 / 854 / 855 (the periphery of L1 keeps its last whole-eye frame, as the 855 level);
// scope B is below 32 px (never windowed, as 858 and below).
// MODES (gta4_quest_lum_native): 0 off (nothing sent, the old path byte-identical); 1 replace (with O-LUM rechecks: every
// kRecheckEvery-th eligible frame runs the old chain AND the native passes into a scratch 5x5, compared at the next
// carrier); 2 oracle only (every eligible frame: the old chain runs whole, the native passes write the scratch: the
// picture is the game's); 3 ceiling (measurement only: rows c..j and the 2 resolves removed, nothing replaces them -
// the 5x5 level freezes: the exposure is wrong, never a default).
// Composes with lum-decim (gta4_quest_lum_every): only frames on which the routine runs the chain are eligible (a
// lum-decim skip frame removes rows c..l anyway). Fail closed: no tag (the old chain) while the renderer is not ready
// (L1 written over the whole eye in both eyes since its creation), blocked (time trip, resource failure) or cooling
// down after a renderer refusal; a renderer refusal on a REPLACE frame leaves the 5x5 level of the last written frame
// (one frame, like a lum-decim skip) and starts the cool-down. Mode 1 replaces only while the renderer's current
// resource generation is VALIDATED (a valid O-LUM PASS, no valid FAIL since: Validation below); unvalidated = a shadow
// frame on every eligible frame (kWUnvalidated).
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_lum_native {

// ---- the guest side ----------------------------------------------------------------------------------------------
// sub_822CF300 call sites (ctx.lr) of rows c, d, f, g, i, j (= quest_lum_decim::kCallers[0..5]).
inline constexpr uint32_t kSkipCallers[6] = {0x822CFF54, 0x822D0010, 0x822D0118, 0x822D01D4, 0x822D02DC, 0x822D0398};
inline constexpr uint32_t kTargetT2 = 12;      // postfx+12: T2's destination (849), the tag's resolve
inline constexpr uint32_t kTargetDrop0 = 28;   // postfx+28: the 853 -> 854 resolve (dropped)
inline constexpr uint32_t kTargetDrop1 = 40;   // postfx+40: the 857 -> 858 resolve (dropped)
inline constexpr uint32_t kTarget5x5 = 48;     // postfx+48: row j's target (861); row k binds its texture (862)
inline constexpr uint32_t kPostFxSpan = 736;   // as nd_lum_decim.h

enum Mode : uint32_t { kOff = 0, kReplace = 1, kOracle = 2, kCeiling = 3, kModes = 4 };
inline uint32_t ClampMode(uint32_t m) { return m < kModes ? m : 0u; }

// The tag carried by T2's ResolveCommand (quest_lum_op): the op in bits 0..7, flags above.
enum Op : uint32_t { kOpNone = 0, kOpReplace = 1, kOpShadow = 2, kOpCeiling = 3 };
inline constexpr uint32_t kOpMask = 0xFFu;
inline constexpr uint32_t kFlagCompare = 0x100u;  // the 5x5 level holds the old chain of the last shadow frame
inline constexpr uint32_t kOpMagic = 0x4C000000u; // 'L' in the top byte: a zero / stray word is never a tag
inline constexpr uint32_t kMagicMask = 0xFF000000u;
inline constexpr uint32_t MakeTag(uint32_t op, bool compare) {
  return kOpMagic | (op & kOpMask) | (compare ? kFlagCompare : 0u);
}
inline constexpr bool TagValid(uint32_t tag) {
  return (tag & kMagicMask) == kOpMagic && (tag & kOpMask) >= kOpReplace && (tag & kOpMask) <= kOpCeiling;
}
inline constexpr uint32_t TagOp(uint32_t tag) { return TagValid(tag) ? (tag & kOpMask) : kOpNone; }
inline constexpr bool TagCompare(uint32_t tag) { return TagValid(tag) && (tag & kFlagCompare) != 0; }

inline constexpr uint32_t kRecheckEvery = 64;  // mode 1: every 64th eligible frame is a shadow frame (O-LUM)
inline constexpr uint32_t kCoolFrames = 64;    // eligible frames of shadow after a renderer refusal of a replace

#ifndef QUEST_LUM_API
#define QUEST_LUM_API __attribute__((visibility("default")))
#endif

// The renderer's feedback (recorder thread writes, guest render thread reads). The title hooks (libmain) and the
// renderer plugin (rexgpu-gta4-native, built with hidden visibility) are different shared objects: an inline variable
// here would be one copy per .so. The one instance lives in librexruntime (quest/lum/lum_feedback_shared.cpp, built
// into rexui, which both link), reached through SharedFeedback().
struct Feedback {
  std::atomic<uint32_t> ready{0};     // L1 was written over the whole eye (both eyes) since it was created
  std::atomic<uint32_t> blocked{0};   // nonzero: the time trip fired or the resources failed (for the session)
  std::atomic<uint32_t> refused{0};   // replace frames the renderer refused (monotonic)
  // a VALID O-LUM PASS of a scratch written under the current resource generation (Validation below) and no valid FAIL
  // since. ready only says L1 is filled; validated says its result was proven equal. Mode 1 replaces only while both
  // are set (Decide; the renderer refuses an unvalidated replace too).
  std::atomic<uint32_t> validated{0};
};
QUEST_LUM_API Feedback& SharedFeedback();

enum class Act : uint8_t { kLegacy = 0, kReplace, kShadow, kCeiling };
enum Why : uint32_t {
  kWEligible = 0,  // (not a refusal)
  kWOff,           // mode 0
  kWNoChain,       // a lum-decim skip frame (the chain is removed anyway): nothing to do
  kWBloom,         // the bloom-guest plan refuses (the blurs read X852: row c must run)
  kWSpan,          // postfx span / a target's texture not derived
  kWBlocked,       // the renderer blocked (trip / resources)
  kWNotReady,      // L1 not yet written over the whole eye: shadow (the warm-up)
  kWCool,          // cooling down after a renderer refusal: shadow
  kWRecheck,       // mode 1's periodic O-LUM shadow frame
  kWUnvalidated,   // ready, but no valid O-LUM PASS of this generation (or a valid FAIL since)
  kWhys
};
inline constexpr const char* kWhyNames[kWhys] = {"eligible", "off",     "no_chain", "bloom",   "span",
                                                 "blocked",  "not_ready", "cool",   "recheck", "unvalidated"};

struct In {
  uint32_t mode = 0;
  bool chain_runs = false;  // the routine runs rows c..l this frame (not a lum-decim skip)
  bool bloom_ok = false;
  bool spans_ok = false;    // postfx readable and the 4 textures derived
  bool ready = false, blocked = false, cooling = false;
  bool validated = false;   // SharedFeedback().validated
  uint64_t eligible = 0;    // eligible frames so far (the recheck slot)
};
struct Out {
  Act act = Act::kLegacy;
  Why why = kWOff;
};
inline Out Decide(const In& in) {
  Out o;
  if (in.mode == kOff || in.mode >= kModes) return o;
  if (!in.chain_runs) return {Act::kLegacy, kWNoChain};
  if (!in.bloom_ok) return {Act::kLegacy, kWBloom};
  if (!in.spans_ok) return {Act::kLegacy, kWSpan};
  if (in.mode == kCeiling) return {Act::kCeiling, kWEligible};  // (measurement only: never waits for the renderer)
  if (in.blocked) return {Act::kLegacy, kWBlocked};
  if (in.mode == kOracle) return {Act::kShadow, kWEligible};
  if (!in.ready) return {Act::kShadow, kWNotReady};
  // a filled L1 is no proof; until a valid O-LUM PASS of this generation every eligible frame is a shadow frame (the
  // old chain runs whole: the picture is the game's, each frame's scratch is compared)
  if (!in.validated) return {Act::kShadow, kWUnvalidated};
  if (in.cooling) return {Act::kShadow, kWCool};
  if (in.eligible % kRecheckEvery == kRecheckEvery - 1) return {Act::kShadow, kWRecheck};
  return {Act::kReplace, kWEligible};
}
inline uint32_t OpOf(Act a) {
  return a == Act::kReplace ? kOpReplace : a == Act::kShadow ? kOpShadow : a == Act::kCeiling ? kOpCeiling : kOpNone;
}
// The rows c..j and the 2 resolves go only on replace / ceiling frames (a shadow frame runs the whole old chain).
inline bool Removes(Act a) { return a == Act::kReplace || a == Act::kCeiling; }

// ---- one frame (the hooks fill it; SubmitNativeResolve reads it on the same thread) -------------------------------
struct Frame {
  Act act = Act::kLegacy;
  uint32_t tag = 0;          // MakeTag(op, compare)
  uint32_t tex_t2 = 0, tex_drop0 = 0, tex_drop1 = 0, tex_5x5 = 0;  // D3D textures (0: never matches)
  uint32_t calls_skipped = 0, resolves_dropped = 0, tagged = 0;
};
inline thread_local Frame* t_frame = nullptr;

inline bool SkipCall(const Frame* f, uint32_t lr) {
  if (!f || !Removes(f->act)) return false;
  for (uint32_t c : kSkipCallers)
    if (c == lr) return true;
  return false;
}
// SubmitNativeResolve: drop a resolve into 854 / 858 on a replace / ceiling frame.
inline bool DropResolve(uint32_t destination_texture) {
  Frame* const f = t_frame;
  if (!f || !Removes(f->act) || !destination_texture) return false;
  if (destination_texture == f->tex_drop0 || destination_texture == f->tex_drop1) {
    ++f->resolves_dropped;
    return true;
  }
  return false;
}
// SubmitNativeResolve: the tag for T2 (its destination is postfx+12's texture); false for every other resolve.
inline bool Tag(uint32_t destination_texture, uint32_t* tag, uint32_t* texture_5x5) {
  Frame* const f = t_frame;
  if (!f || !f->tag || !destination_texture || destination_texture != f->tex_t2 || f->tagged) return false;
  *tag = f->tag;
  *texture_5x5 = f->tex_5x5;
  ++f->tagged;
  return true;
}

// The title's persistent state (guest render thread).
struct State {
  uint32_t mode = 0;
  uint64_t eligible = 0;
  uint32_t cool = 0;           // eligible frames of shadow left
  uint32_t refused_seen = 0;   // SharedFeedback().refused at the last look
  bool last_chain_shadow = false;  // the last frame that ran rows c..j was a tagged shadow frame (its T2 tagged)
  uint64_t frames = 0, acts[4] = {}, whys[kWhys] = {};
  uint64_t calls_skipped = 0, resolves_dropped = 0, untagged = 0, cool_starts = 0;
};
inline void Latch(State& s, uint32_t mode) {
  mode = ClampMode(mode);
  if (mode == s.mode) return;
  s.mode = mode;
  s.eligible = 0;
  s.cool = 0;
  s.last_chain_shadow = false;
}
// Before the routine: the cool-down bookkeeping from the renderer's refusal counter.
inline void NoteFeedback(State& s, uint32_t refused_now) {
  if (refused_now != s.refused_seen) {
    s.refused_seen = refused_now;
    s.cool = kCoolFrames;
    ++s.cool_starts;
  }
}
// After the routine: the counters and the compare flag of the next carrier.
inline void Account(State& s, const Out& o, const Frame& f, bool chain_runs) {
  ++s.frames;
  ++s.acts[uint32_t(o.act)];
  ++s.whys[o.why];
  s.calls_skipped += f.calls_skipped;
  s.resolves_dropped += f.resolves_dropped;
  if (f.tag && !f.tagged) ++s.untagged;  // (T2 was not seen: the renderer did nothing this frame)
  if (o.act != Act::kLegacy && s.cool && o.why != kWNoChain) --s.cool;
  // which content does the 5x5 level hold now: the old chain's of a tagged shadow frame (comparable with its scratch)?
  if (o.act == Act::kShadow) s.last_chain_shadow = f.tagged != 0;
  else if (o.act == Act::kReplace || o.act == Act::kCeiling) s.last_chain_shadow = false;
  else if (chain_runs) s.last_chain_shadow = false;  // the old chain ran untagged: no scratch of this frame
}

inline std::string TitleLine(const State& s, const char* why) {
  std::string w;
  for (uint32_t i = 1; i < kWhys; ++i) {
    char b[48];
    std::snprintf(b, sizeof(b), "%s%s:%llu", i > 1 ? "," : "", kWhyNames[i], (unsigned long long)s.whys[i]);
    w += b;
  }
  char buf[640];
  std::snprintf(buf, sizeof(buf),
                "lum-native mode=%u frames=%llu legacy=%llu replace=%llu shadow=%llu ceiling=%llu calls_skipped=%llu "
                "resolves_dropped=%llu untagged=%llu cool_starts=%llu why[%s] ready=%u blocked=%u why_line=%s",
                s.mode, (unsigned long long)s.frames, (unsigned long long)s.acts[0], (unsigned long long)s.acts[1],
                (unsigned long long)s.acts[2], (unsigned long long)s.acts[3], (unsigned long long)s.calls_skipped,
                (unsigned long long)s.resolves_dropped, (unsigned long long)s.untagged,
                (unsigned long long)s.cool_starts, w.c_str(), SharedFeedback().ready.load(std::memory_order_relaxed),
                SharedFeedback().blocked.load(std::memory_order_relaxed), why);
  return buf;
}

// ---- the renderer side: sizes, the kernels' CPU model, the oracle ------------------------------------------------
inline constexpr uint32_t kBox = 8;        // 849 -> 855: 3 halvings
inline constexpr uint32_t kMid = 40;       // the 857 level (fixed 40 x 40 in the guest)
inline constexpr uint32_t kOut = 5;        // the 861 level
inline constexpr uint32_t kMinSide = 32;   // below this the eye window does not apply (stereo_tape EyeWindowRect)
// 849's size -> L1's (0: refused). Exact boxes only (each halving even): the guest sizes w/4 .. w/16 are then exact.
inline bool L1Size(uint32_t w2, uint32_t h2, uint32_t* w1, uint32_t* h1) {
  if (!w2 || !h2 || w2 % kBox || h2 % kBox || w2 > 8192 || h2 > 8192) return false;
  *w1 = w2 / kBox;
  *h1 = h2 / kBox;
  return *w1 >= kMid / 2 && *h1 >= kMid / 2;  // (the 40-tap step must undersample or match, as 90x93 -> 40)
}

// The CPU model of the two shaders (the GLSL in quest/lum/shaders mirrors these lines; the tests compare this model
// with a literal level-by-level model of the guest chain).
// Hardware bilinear (clamp) of a float image at a normalized coordinate (the reference: exact fp32 weights).
inline float Bilinear(const float* img, uint32_t w, uint32_t h, float u, float v, uint32_t stride = 1,
                      uint32_t ch = 0) {
  const float x = u * float(w) - 0.5f, y = v * float(h) - 0.5f;
  const float fx = std::floor(x), fy = std::floor(y);
  const float ax = x - fx, ay = y - fy;
  auto at = [&](int i, int j) {
    i = i < 0 ? 0 : i >= int(w) ? int(w) - 1 : i;
    j = j < 0 ? 0 : j >= int(h) ? int(h) - 1 : j;
    return img[(size_t(j) * w + size_t(i)) * stride + ch];
  };
  const int i0 = int(fx), j0 = int(fy);
  const float top = at(i0, j0) + (at(i0 + 1, j0) - at(i0, j0)) * ax;
  const float bot = at(i0, j0 + 1) + (at(i0 + 1, j0 + 1) - at(i0, j0 + 1)) * ax;
  return top + (bot - top) * ay;
}
// dp3(rgb.zxy, c255.xyz) of PS_AverageLum0: c255 = (0.0720999986, 0.212500006, 0.715399981), literals 0x3D93A92A,
// 0x3E59999A, 0x3F372474.
inline constexpr float kLumB = 0.0720999986f, kLumR = 0.212500006f, kLumG = 0.715399981f;
inline float Dp3(float r, float g, float b) { return b * kLumB + r * kLumR + g * kLumG; }
// The resolve's 2x2 mean ((s(0,0) + s(0,1)) + s(1,0)) + s(1,1)) * 0.25 (resolve_convert_ps.glsl resolve_scaled).
inline float ResolveMean(float s00, float s01, float s10, float s11) { return (((s00 + s01) + s10) + s11) * 0.25f; }
// A bilinear tap on a texel corner (2:1): the 4 texels' mean in the filter's order (lerp in x, then y).
inline float CornerMean(float s00, float s10, float s01, float s11) {
  const float top = s00 + (s10 - s00) * 0.5f, bot = s01 + (s11 - s01) * 0.5f;
  return top + (bot - top) * 0.5f;
}

// Scope A for L1 texel (x, y): src = 849 as RGBA float (w2 x h2, 4 floats a texel).
inline float KernelA(const float* src, uint32_t w2, uint32_t h2, uint32_t x, uint32_t y) {
  auto lum853 = [&](uint32_t qx, uint32_t qy) {  // c853's tap at the 849 corner (2q + 1)
    const float u = float(2 * qx + 1) / float(w2), v = float(2 * qy + 1) / float(h2);
    return Dp3(Bilinear(src, w2, h2, u, v, 4, 0), Bilinear(src, w2, h2, u, v, 4, 1), Bilinear(src, w2, h2, u, v, 4, 2));
  };
  auto lum854 = [&](uint32_t sx, uint32_t sy) {
    return ResolveMean(lum853(2 * sx, 2 * sy), lum853(2 * sx, 2 * sy + 1), lum853(2 * sx + 1, 2 * sy),
                       lum853(2 * sx + 1, 2 * sy + 1));
  };
  return CornerMean(lum854(2 * x, 2 * y), lum854(2 * x + 1, 2 * y), lum854(2 * x, 2 * y + 1),
                    lum854(2 * x + 1, 2 * y + 1));
}
// Scope B for 5x5 texel (x, y): l1 = L1 (w1 x h1 floats).
inline float KernelB(const float* l1, uint32_t w1, uint32_t h1, uint32_t x, uint32_t y) {
  auto v857 = [&](uint32_t kx, uint32_t ky) {
    return Bilinear(l1, w1, h1, (float(kx) + 0.5f) / float(kMid), (float(ky) + 0.5f) / float(kMid));
  };
  auto v858 = [&](uint32_t mx, uint32_t my) {
    return ResolveMean(v857(2 * mx, 2 * my), v857(2 * mx, 2 * my + 1), v857(2 * mx + 1, 2 * my),
                       v857(2 * mx + 1, 2 * my + 1));
  };
  auto v859 = [&](uint32_t nx, uint32_t ny) {
    return CornerMean(v858(2 * nx, 2 * ny), v858(2 * nx + 1, 2 * ny), v858(2 * nx, 2 * ny + 1),
                      v858(2 * nx + 1, 2 * ny + 1));
  };
  return CornerMean(v859(2 * x, 2 * y), v859(2 * x + 1, 2 * y), v859(2 * x, 2 * y + 1), v859(2 * x + 1, 2 * y + 1));
}

// PS_AverageLum2's per-axis texel weights over the 5x5 level (16 taps on texel corners: [0.5, 1, 1, 1, 0.5]); the
// shader's factor (1/9 x Exposure) cancels in a relative compare.
inline constexpr float kW5[5] = {0.5f, 1.0f, 1.0f, 1.0f, 0.5f};
inline double CurLumSum(const float* l5) {
  double s = 0.0;
  for (uint32_t y = 0; y < kOut; ++y)
    for (uint32_t x = 0; x < kOut; ++x) s += double(kW5[x]) * double(kW5[y]) * double(l5[y * kOut + x]);
  return s;
}

// O-LUM: the native 5x5 (scratch of a shadow frame) against the old chain's 5x5 of the same frame.
// Tolerance: relative 2^-10 on CurLum (the composite divides by the adapted luminance: a relative error e is the same
// relative error of the linear colour; with the final gamma g <= 1 that is <= 255 * e = 0.25 of an 8-bit code at
// full scale) and 2^-8 per texel (a texel carries 1/16 .. 1/64 of the weight).
inline constexpr double kTolCur = 1.0 / 1024.0, kTolTexel = 1.0 / 256.0;
struct Compare {
  bool valid = false;      // both finite and the reference CurLum > 0
  bool pass = false;
  double rel_cur = 0.0;    // |n - l| / |l| of the weighted sums
  double rel_texel = 0.0;  // max over texels of |n - l| / max(|l|, 1e-6 * |mean l|)
  double codes = 0.0;      // 255 * rel_cur (upper bound in 8-bit codes, gamma <= 1)
};
inline Compare CompareLevels(const float* native5, const float* legacy5) {
  Compare c;
  double mean = 0.0;
  for (uint32_t i = 0; i < kOut * kOut; ++i) {
    if (!std::isfinite(native5[i]) || !std::isfinite(legacy5[i])) return c;
    mean += std::fabs(double(legacy5[i]));
  }
  mean /= double(kOut * kOut);
  const double n = CurLumSum(native5), l = CurLumSum(legacy5);
  if (!(l > 0.0)) return c;
  c.valid = true;
  c.rel_cur = std::fabs(n - l) / l;
  const double floor = mean > 0.0 ? mean * 1e-6 : 1e-30;
  for (uint32_t i = 0; i < kOut * kOut; ++i) {
    const double d = std::fabs(double(native5[i]) - double(legacy5[i]));
    const double r = d / std::fmax(std::fabs(double(legacy5[i])), floor);
    c.rel_texel = r > c.rel_texel ? r : c.rel_texel;
  }
  c.codes = 255.0 * c.rel_cur;
  c.pass = c.rel_cur <= kTolCur && c.rel_texel <= kTolTexel;
  return c;
}

// ---- validation of a resource generation ------------------------------------
// Before: ready (L1 filled whole-eye) alone let mode 1 replace the old chain on 63 of 64 eligible frames, and a valid
// O-LUM FAIL only bumped a counter. Now a generation = what the native result depends on besides the frame's pixels:
// L1's size, 849's native image (source), the 5x5 texture's native image (destination) and scope A's stereo treatment
// kind (quest_stereo::ScopeTreatment::kind; 0 off Android). Replacement is allowed only while the CURRENT generation is
// validated: a VALID compare that PASSED, of a scratch written under this generation, with no valid FAIL since.
//   * a generation change revokes (validated = false; the next compares of the new generation decide);
//   * a valid FAIL revokes AND latches the refusal for this generation: a later PASS of the same generation does not
//     validate it again (counted latched_passes). Before, the next PASS - from the all-shadow regime after the
//     revocation, where the old chain runs every frame, not from the replacement regime whose recheck had just FAILED -
//     re-validated it: a loop "replace -> FAIL -> revoke + 64 cool frames -> PASS -> replace". Only a new generation (a
//     resource change) gets a new chance, and after kMaxFailedGens generations with a valid FAIL no generation is
//     validated again for the session (exhausted: mode 1 = shadow frames = the game's chain);
//   * an invalid compare (non-finite, reference CurLum <= 0, no copy source) neither validates nor revokes (no evidence);
//   * a compare of a scratch from an older generation (written before the change) is stale: ignored.
// Tolerances are CompareLevels' (unchanged).
struct GenKey {
  uint32_t l1_w = 0, l1_h = 0;
  uint64_t src = 0, dst = 0;  // the native images' generations (0: unknown, never validated)
  uint32_t stereo = 0;
  bool operator==(const GenKey& o) const {
    return l1_w == o.l1_w && l1_h == o.l1_h && src == o.src && dst == o.dst && stereo == o.stereo;
  }
  bool operator!=(const GenKey& o) const { return !(*this == o); }
  bool Known() const { return l1_w && l1_h && src && dst; }
};
// The renderer's key of one tagged frame (one call in lum_native.inc, pinned by the source contract).
inline GenKey MakeGenKey(uint32_t l1_w, uint32_t l1_h, uint64_t src, uint64_t dst, uint32_t stereo) {
  GenKey k;
  k.l1_w = l1_w;
  k.l1_h = l1_h;
  k.src = src;
  k.dst = dst;
  k.stereo = stereo;
  return k;
}
enum VNote : uint32_t { kVStale = 0, kVInvalid, kVPass, kVFail, kVNotes };
inline constexpr const char* kVNoteNames[kVNotes] = {"stale", "invalid", "pass", "fail"};
class Validation {
 public:
  static constexpr uint32_t kMaxFailedGens = 3;  // generations with a valid FAIL before the session gives up
  // The generation of this tagged frame (op 1 / 2, after scope A). Returns true when it changed (validation revoked).
  bool Observe(const GenKey& k) {
    if (k == key_ && gen_) return false;
    key_ = k;
    ++gen_;
    validated_ = false;
    latched_ = false;  // (a new generation: a new chance, unless exhausted)
    return true;
  }
  uint64_t Gen() const { return gen_; }
  const GenKey& Key() const { return key_; }
  // One completed compare of a scratch written under generation g.
  VNote Note(uint64_t g, bool valid, bool pass) {
    VNote n = kVStale;
    if (g == 0 || g != gen_ || !key_.Known()) {
      n = kVStale;
    } else if (!valid) {
      n = kVInvalid;
    } else if (pass) {
      n = kVPass;
      if (latched_ || Exhausted()) {
        ++latched_passes_;  // (a proven mismatch of this generation / session: a PASS does not undo it)
      } else {
        if (!validated_) ++validations_;
        validated_ = true;
      }
    } else {
      n = kVFail;
      if (validated_) ++revocations_;
      validated_ = false;
      if (!latched_) ++failed_gens_;
      latched_ = true;
      ++fails_;
    }
    ++notes_[n];
    return n;
  }
  bool Validated() const { return validated_; }
  bool Latched() const { return latched_; }                         // this generation had a valid FAIL
  bool Exhausted() const { return failed_gens_ >= kMaxFailedGens; }  // no generation is validated again
  uint64_t Validations() const { return validations_; }  // unvalidated -> validated edges
  uint64_t Revocations() const { return revocations_; }  // validated -> FAIL edges
  uint64_t Fails() const { return fails_; }
  uint64_t FailedGens() const { return failed_gens_; }
  uint64_t LatchedPasses() const { return latched_passes_; }
  uint64_t Notes(VNote n) const { return n < kVNotes ? notes_[n] : 0; }
  void Reset() { *this = Validation{}; }

 private:
  GenKey key_;
  uint64_t gen_ = 0;
  bool validated_ = false, latched_ = false;
  uint64_t validations_ = 0, revocations_ = 0, fails_ = 0, failed_gens_ = 0, latched_passes_ = 0;
  uint64_t notes_[kVNotes] = {};
};

// The renderer's refusals (one frame each, by reason).
enum RWhy : uint32_t {
  kRTag = 0,     // a tag word that is not one
  kRT2,          // T2 itself was not recorded
  kRSrc,         // 849: missing / not RGBA16F colour 1x / no view / undefined layout / padded
  kRSize,        // 849's size is not 8-divisible (L1Size)
  kRDst,         // the 5x5 texture: missing / not R32F 5x5 / no attachment usage
  kRRes,         // the passes' resources (modules, pipelines, images, sets)
  kRDead,        // the stereo layer would skip scope A (dead skip)
  kRBlocked,     // blocked for the session (trip / resources)
  kRNotFull,     // a replace frame on an L1 not yet written whole in both eyes (after an L1 re-create): scratch only
  kRUnvalidated, // a replace frame of a generation not validated (the title a frame behind a revocation / a
                 // generation change): scratch only, not compared, the 5x5 keeps its last value
  kRWhys
};
inline constexpr const char* kRWhyNames[kRWhys] = {"tag",  "t2",   "src",     "size", "dst",
                                                   "res",  "dead", "blocked", "l1",   "unvalidated"};
inline constexpr double kTripMs = 3.0;  // a pass pair over 3 ms of GPU time blocks the feature for the session

// ---- the renderer's per-frame decisions (pure, host-tested; lum_native.inc only calls them) ------
// After scope A of an op 1 / 2 frame: what scope B writes and whether the scratch is a compare candidate.
//   not_full: a replace frame on an L1 not yet written whole (scratch only, refused kRNotFull);
//   unvalidated: a replace frame of a generation not validated (scratch only, refused kRUnvalidated);
//   write_dst: scope B writes the 5x5 texture (a replace that is neither);
//   scratch_compare: the scratch becomes the next compare's candidate - a SHADOW frame only (the old chain rewrites the
//     5x5 after it; a refused replace's scratch has no chain output to pair with: the 5x5 keeps its last value).
struct RPlan {
  bool not_full = false, unvalidated = false, write_dst = false, scratch_compare = false;
};
inline RPlan PlanFrame(uint32_t op, bool l1_full, bool validated) {
  RPlan p;
  p.not_full = op == kOpReplace && !l1_full;
  p.unvalidated = op == kOpReplace && !p.not_full && !validated;
  p.write_dst = op == kOpReplace && !p.not_full && !p.unvalidated;
  p.scratch_compare = op == kOpShadow;
  return p;
}
// The O-LUM compare at the top of a tagged frame: the scratch of the previous renderer call (a shadow frame) against
// the 5x5 texture, which then holds that frame's old-chain output. seq: this call's number (every LumNativeAfterT2 call
// counts, refusals and ceiling frames too); s5_seq / s5_dst: the call and the 5x5 image the scratch was written under.
// A scratch not written by the IMMEDIATELY previous call is stale - a call between them (refused before the compare
// block, a busy readback slot, a dead-skipped scratch) let the old chain write the 5x5 again, and the pair would be
// scratch(N) vs chain(N+1). Stale / re-created 5x5: dropped (the scratch is spent).
enum CmpAct : uint32_t { kCmpNone = 0, kCmpStale, kCmpBusy, kCmpCopy };
struct CmpIn {
  bool tag_compare = false, s5_written = false, copy_src = false, rb_busy = false;
  uint64_t s5_dst = 0, dst = 0, s5_seq = 0, seq = 0;
};
struct CmpPlan {
  bool invalid_no_src = false;  // the 5x5 texture cannot be a copy source (counted invalid; the scratch is kept)
  CmpAct act = kCmpNone;
};
inline CmpPlan PlanCompare(const CmpIn& in) {
  CmpPlan p;
  if (!in.tag_compare || !in.s5_written) return p;
  p.invalid_no_src = !in.copy_src;
  if (in.s5_dst != in.dst || in.s5_seq + 1 != in.seq) {
    p.act = kCmpStale;
  } else if (in.copy_src) {
    p.act = in.rb_busy ? kCmpBusy : kCmpCopy;
  }
  return p;
}

}  // namespace quest_lum_native
