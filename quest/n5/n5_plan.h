// N5 "native light": the pure part of steps 0-2.
//   * gta4_quest_n5's bits, the latch and its refusals;
//   * S-EFT (n5:1): the sun-family test and the early-fragment-tests key rule GetOrCreatePipeline uses, the pipeline
//     eligibility of a sun draw, the O-SEFT output compare and its verdicts;
//   * the narrow role scan of the lamp block (no NFG Classify): lamp pairs, the fixed-state check of R2 1.2, the clip
//     class, the residue latch, the carrier, segments, caps and the why[] counters; the record-time admission (views /
//     samplers under the family stage map, the frame constants, G7) as a pure judge;
//   * the step-0 census of the lamp block and the R2 813.a chain (`a813=`, the fog fold through the 823 read).
// L (value 4) is built (its pure list / binning / oracle part: n5_list.h); EM / LT / FUSED / SUNN are refused
// not_built; value 16 is a dry run. The compact command list (N5CmdSink) and the kept plan (N5ScanInto), the spatial
// residue latch (footprints: N5NdcBall), segments up to kN5MaxChunks, constant-bank reads without materializing
// (N5ReadBankWords), the fam / latch counters. The list built one command at a time where the commands are produced
// (N5IncFrame, N5PairFacts, N5ApplyFacts, N5RedoFacts, the self-check N5IncEqual), the ball's own footprint
// (N5NdcBallRaw / N5NdcShift), the plan-cost histogram.
//
// Pure header: std + the pure deferred / NFG headers (host test quest/n5/tests/n5_plan_test.cpp). Included at global
// scope (tests) and inside namespace rex::graphics::gta4_native (graphics_system.cpp via quest/nfg/nfg_cvars.inc);
// every function is inline. The deferred-light hashes come from nfg_phase_logic.h (kNfgVs*, kNdGmPs*), so no quest_nd
// namespace lookup is needed inside graphics_system.cpp.
#pragma once

#include <atomic>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#if defined(_MSC_VER) && !defined(__clang__)
#include <xmmintrin.h>  // (_mm_prefetch: N5Prefetch on the MSVC host build)
#endif

#include "../nfg/nfg_phase.h"
#include "../nfg/nfg_phase_logic.h"
#include "../deferred/nd_la_clip.h"  // (NdLaClip, the point-lamp k proof)
#include "n5_list.h"

namespace quest_n5 {

// ---- gta4_quest_n5 ------------------------------------------------------------------------------------------
inline constexpr uint32_t kN5Seft = 1u;      // early tests for stencil-read-only, depth-off sun pipelines (exact)
inline constexpr uint32_t kN5Em = 2u;        // emissive HDR runs (not built)
inline constexpr uint32_t kN5L = 4u;         // tiled lamps (steps 3-6; as built)
inline constexpr uint32_t kN5Lt = 8u;        // title-side lamp list (research, not built; needs 4)
inline constexpr uint32_t kN5Dry = 16u;      // role scan + record-time admission counters, no picture change
inline constexpr uint32_t kN5Fused = 32u;    // research (not built)
inline constexpr uint32_t kN5Sunn = 64u;     // native sun oracle (not built)
inline constexpr uint32_t kN5Oracle = 128u;  // with gta4_quest_n5_oracle N: O-N5 when L is latched (or D's live B -
                                             // O-N5 on the D chunk), else O-SEFT
inline constexpr uint32_t kN5Neg = 256u;     // with gta4_quest_n5_neg id (O-N5: c1..c9, D also c10; O-SEFT: id 1)
// (S0) D, the lamp pass replacement (hybrid tiled B + volumes C): latched when gta4_quest_n5 has 512; the mode is
// gta4_quest_n5_d (N5LatchIn::d_mode, read only with 512). Mode 0 / 1 = the dry plan (N5WalkEnd: the D plan of every
// frame, nothing drawn, the n5d-plan line, the lamp dump); mode >= 2 (live B, S2) is refused not_built in this build.
// (S1) gta4_quest_n5d_ceiling (N5LatchIn::d_ceiling, read only with 512): 1 = the nearx ceiling arm, D's first live arm
// (mode 1 only): the frame's one D chunk skips the marks and contributions of its NEAR pairs (the role skip) and draws
// nothing in their place - the picture is WRONG (a ceiling, as lampsx); a GPU work arm (timestamps, N5's trip). 3 =
// nearc, the C0 discriminator: the role skip of the NEAR pairs' CONTRIBUTIONS only (the marks recorded: the mark cost =
// nearx - nearc); 4 = nearm, their marks only (the contributions recorded; they then stencil-reject). Other values (2,
// >= 5): not_built.
// (S2) gta4_quest_n5_d 2 = LIVE B (kN5DModeB): the frame's FAR lamps drawn by ONE native B draw at the block's head
// (n5_lamps_d.frag), their marks and contributions skipped by the role skip; NEAR and LEFT pairs recorded by the title
// in place after it. GPU work (timestamps, N5's trip); refused with a ceiling arm (one live arm at a time), with la /
// D5 (one owner of the marks; the module has no D5 806 decode), without the stereo shift pair (stereo_cam 3), without
// the 64 KiB UBO range / the module / the fragment subgroup vote + arithmetic ops (N5LatchIn::d_ubo_ok / d_shader_ok).
// gta4_quest_n5_d >= 3: not_built.
inline constexpr uint32_t kN5D = 512u;
inline constexpr uint32_t kN5DModeB = 2u;
inline constexpr uint32_t kN5Known = 0x3FFu;
inline constexpr uint32_t kN5NotBuilt = kN5Em | kN5Lt | kN5Fused | kN5Sunn;  // (steps 7 / 8 / research)
// Bits that change GPU work (need the frame bracket timestamps: the trip): S-EFT, L and the oracles' replays.
inline constexpr uint32_t kN5Work = kN5Seft | kN5L | kN5Oracle | kN5Neg;
// (S1) D's live arm is GPU work but no cvar bit of kN5Work (the dry plan stays a counter mode, and kN5Work's value is
// inlined into N0's frame bracket, a non-N5 function): N5Latch ORs this bit into the MEMBER n5_bits_ while the arm is
// latched, so the bracket (nfg_ceiling.inc: n5_bits_ & kN5Work) opens and feeds N5's own trip. The member is read for
// no other bit of kN5Work (graphics_system.cpp reads kN5L of it); N5State::bits / the n5 line never carry it.
// quest/n5/tests/run_n5_tests.sh fails on any new reader of the member outside quest/n5 (it would see kN5Neg under
// nearx).
inline constexpr uint32_t kN5DLiveWork = kN5Neg;
static_assert((kN5DLiveWork & kN5Work) && !(kN5DLiveWork & (kN5L | kN5D)), "S1: the bracket's surrogate bit");
inline constexpr uint32_t kN5BitCount = 10;
inline constexpr const char* kN5BitNames[kN5BitCount] = {"seft", "em",   "l",      "lt",  "dry",
                                                         "fused", "sunn", "oracle", "neg", "d"};
inline std::string N5BitsText(uint32_t bits) {
  if (!bits) return "0";
  std::string s;
  for (uint32_t i = 0; i < kN5BitCount; ++i)
    if (bits >> i & 1u) {
      if (!s.empty()) s += '|';
      s += kN5BitNames[i];
    }
  return s;
}

// ---- ceiling 262144 emis: the built-in emissive PS list (step 0: filled from the step-0 census; EMPTY in this
// build - the census line's l_other_ps names the candidates; until then gta4_quest_n5_emis_ps adds hashes at launch
// without a rebuild). Entries [0, kN5EmissivePsCount) are used.
inline constexpr uint64_t kN5EmissivePs[1] = {0};
inline constexpr uint32_t kN5EmissivePsCount = 0;
// "hhhh,0xhhhh;hhhh ..." -> hashes (hex, with or without 0x; separators: comma, semicolon, space). Bad tokens skipped.
inline std::vector<uint64_t> N5ParseHashList(const std::string& text) {
  std::vector<uint64_t> out;
  for (uint32_t i = 0; i < kN5EmissivePsCount; ++i) out.push_back(kN5EmissivePs[i]);
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && (text[i] == ',' || text[i] == ';' || text[i] == ' ')) ++i;
    size_t j = i;
    while (j < text.size() && text[j] != ',' && text[j] != ';' && text[j] != ' ') ++j;
    std::string tok = text.substr(i, j - i);
    i = j;
    if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) tok = tok.substr(2);
    if (tok.empty() || tok.size() > 16) continue;
    uint64_t v = 0;
    bool ok = true;
    for (char ch : tok) {
      const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                    : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
      if (d < 0) {
        ok = false;
        break;
      }
      v = v << 4 | uint64_t(d);
    }
    if (ok && v && std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
  }
  return out;
}

// ---- refusals ------------------------------------------------------------------------------------------------
enum N5Refuse : uint8_t {
  kRfCeiling = 0,  // any debug.gta4.nfg_ceiling bit: every bit
  kRfNoTs,         // no timestamps on the queue (no GPU bit without its trip)
  kRfTripped,      // the trip dropped the bit (until the cvar changes)
  kRfFailed,       // an O-SEFT FAIL latched S-EFT off (until the cvar changes)
  kRfNotBuilt,     // em / l / lt / fused / sunn
  kRfDepends,      // lt without l; oracle without seft (the only oracle built); neg without oracle; (S1) l with D's
                   // live arm (one owner of the lamp block)
  kRfLa,           // nd_la / nd_marks / nd_light_earlyout on (one owner of the marks): l only; (S1) and D's live arm
                   // (it skips marks)
  kRfD5,           // D5 live: l only (its 806 decode variant does not exist)
  kRfMat,          // retired: never refuses (N2-MAT renames 806's sampled slot only; kept for the names / logs)
  kRfStereo,       // debug.gta4.stereo_cam != 3: l only
  kRfUboRange,     // no set-2 UBO layout / maxUniformBufferRange < 32 KiB / not the indexed descriptor backend: l only
  kRfShader,       // the N5 SPIR-V header is a placeholder / the module or the subgroup ops are unavailable: l only
  kRfCount
};
inline constexpr const char* kRefuseNames[kRfCount] = {"ceiling", "no_ts",  "tripped", "failed",    "not_built", "depends",
                                                       "la",      "d5",     "mat",     "stereo",    "ubo_range", "shader"};
struct N5LatchIn {
  uint32_t cvar = 0;
  uint32_t ceiling = 0;     // debug.gta4.nfg_ceiling as wanted (nfg_->want)
  bool timestamps = true;   // NfgTripInit (asked only when a work bit is set)
  uint32_t tripped = 0, failed = 0;
  bool la = false, d5 = false, stereo_ok = true;
  bool mat = false;  // N2-MAT latched (informational, never a refusal)
  bool ubo_ok = true, shader_ok = true;  // (steps 4 / 3: L only)
  uint32_t d_mode = 1;  // gta4_quest_n5_d (0 with bit 512 set = 1, the dry plan); >= 2 (live B): not built
  uint32_t d_ceiling = 0;  // (S1 / C0) gta4_quest_n5d_ceiling (read only with 512): 1 nearx, 3 nearc, 4 nearm; 2 /
                           // >= 5 not built
  bool d_ubo_ok = true, d_shader_ok = true;  // (S2, live B only) the 64 KiB set-2 UBO range; the D module + its
                                             // fragment subgroup ops (basic, vote, arithmetic)
};
struct N5LatchOut {
  uint32_t bits = 0;
  std::array<uint32_t, kRfCount> refused{};
  bool d_live = false;  // (S1 / C0) D latched with a live arm (nearx / nearc / nearm; live B): work (timestamps,
                        // the trip), L refused
  bool d_b = false;     // (S2) ... and that arm is live B (gta4_quest_n5_d 2)
};
// (S1) the live ceiling arms of gta4_quest_n5d_ceiling (N5DCeil below): 1 nearx, 3 nearc, 4 nearm
inline constexpr bool N5DCeilLive(uint32_t ceil) { return ceil == 1u || ceil == 3u || ceil == 4u; }
inline N5LatchOut N5Latch(const N5LatchIn& in) {
  N5LatchOut o;
  uint32_t b = in.cvar & kN5Known;
  const auto refuse = [&](uint32_t mask, N5Refuse why) {
    const uint32_t hit = b & mask;
    if (!hit) return;
    o.refused[why] |= hit;
    b &= ~hit;
  };
  if (in.ceiling) refuse(kN5Known, kRfCeiling);
  refuse(kN5NotBuilt, kRfNotBuilt);
  if (in.d_mode > kN5DModeB) refuse(kN5D, kRfNotBuilt);  // (S2: 0 / 1 the dry plan, 2 live B)
  if (in.d_ceiling && !N5DCeilLive(in.d_ceiling)) refuse(kN5D, kRfNotBuilt);  // (S1 / C0: 1, 3, 4 only)
  if (in.d_mode == kN5DModeB && in.d_ceiling) refuse(kN5D, kRfNotBuilt);  // (S2: one live arm at a time)
  refuse(in.tripped, kRfTripped);
  refuse(in.failed, kRfFailed);
  // (S2) live B's own needs: the stereo shift pair, the 64 KiB range, the module and its subgroup ops; D5 (the
  // module reads 806 as L does: no D5 decode)
  if ((b & kN5D) && in.d_mode == kN5DModeB) {
    if (!in.stereo_ok) refuse(kN5D, kRfStereo);
    if (!in.d_ubo_ok) refuse(kN5D, kRfUboRange);
    if (!in.d_shader_ok) refuse(kN5D, kRfShader);
    if (in.d5) refuse(kN5D, kRfD5);
  }
  // (S1) D's live arm: work (no timestamps -> no trip -> refused), one owner of the marks (la), and the lamp block's
  // one owner (L refused while it is latched). The dry plan (ceiling 0, mode 0 / 1) stays a counter mode: none of
  // these.
  const auto d_live = [&] { return (b & kN5D) && (N5DCeilLive(in.d_ceiling) || in.d_mode == kN5DModeB); };
  if (d_live() && in.la) refuse(kN5D, kRfLa);
  if (d_live() && !in.timestamps) refuse(kN5D, kRfNoTs);
  if (d_live()) refuse(kN5L, kRfDepends);
  if (in.la) refuse(kN5L, kRfLa);
  if (in.d5) refuse(kN5L, kRfD5);
  // kRfMat retired: never refuses. MAT (gta4_quest_n2 1) only puts MAT's R8 {R,R,R,R} view (the same stencil byte as
  // 806's .b) into 806's sampled slot - no module variant, no attachment. L's draw reads that slot through the
  // carrier's stage 5 with the carrier's NEAREST sampler as a float, and the byte enters its output only through
  // ndStencilGates' 0 / 1 gates; the carrier and every ps5 / ps6 / ps9 contribution are MAT readers its bind audit
  // checks. The device proof of L's own module on MAT is O-N5 on renamed frames (`n5 l-sample ... mat=live`; the gate
  // st >= 128 has no margin at s = 128, so the decode must be today's).
  if (!in.stereo_ok) refuse(kN5L, kRfStereo);
  if (!in.ubo_ok) refuse(kN5L, kRfUboRange);
  if (!in.shader_ok) refuse(kN5L, kRfShader);
  if (!(b & kN5L)) refuse(kN5Lt, kRfDepends);
  // (O-N5 when L is latched, else O-SEFT; O-N5 on the D chunk while live B is latched - the ceiling arms draw
  // nothing: no oracle)
  if (!(b & (kN5Seft | kN5L)) && !(d_live() && in.d_mode == kN5DModeB)) refuse(kN5Oracle, kRfDepends);
  if (!(b & kN5Oracle)) refuse(kN5Neg, kRfDepends);
  if (!in.timestamps) refuse(kN5Work, kRfNoTs);
  o.bits = b;
  o.d_live = d_live();
  o.d_b = o.d_live && in.d_mode == kN5DModeB;
  return o;
}

// ---- S-EFT -----------------------------------------------------------------------------------------------
// The sun / moon family (ps0..ps3): the only pixel shaders S-EFT changes (clouds and water are left out: water_e2
// writes depth, the clouds are unmeasured).
inline bool N5SeftFamily(uint64_t ps) {
  return ps == kNdGmPs0 || ps == kNdGmPs1 || ps == kNdGmPs2 || ps == kNdGmPs3;
}
// GetOrCreatePipeline's early-fragment-tests rule. `base` = the cvar, no temporal shader, a pixel shader with an EFT
// module. Today: depth test on, no depth write, stencil writes nothing. S-EFT (seft_draw: n5:1 latched and a sun-family
// PS) adds: depth test OFF with the stencil test on and writing nothing. Either way NOTHING is written by the tests, so
// running them before shading changes only which fragments are shaded, never what is stored (Vulkan: exact).
inline bool N5EarlyTests(bool base, bool depth_enable, bool depth_write, bool stencil_enable,
                         bool stencil_writes_nothing, bool seft_draw) {
  return base && !depth_write && stencil_writes_nothing && (depth_enable || (seft_draw && stencil_enable));
}
// The stencil ops of a draw write nothing (as GetOrCreatePipeline judges them: the ops, not the dynamic write mask).
inline bool N5StencilWritesNothing(bool stencil_enable, bool two_sided, uint32_t fail, uint32_t zfail, uint32_t pass,
                                   uint32_t ccw_fail, uint32_t ccw_zfail, uint32_t ccw_pass) {
  return !stencil_enable || (!fail && !zfail && !pass && (!two_sided || (!ccw_fail && !ccw_zfail && !ccw_pass)));
}
// A sun draw S-EFT changes (the O-SEFT sample): sun family, stencil test on and writing nothing, depth test off.
inline bool N5SeftDraw(uint64_t ps, bool depth_enable, bool depth_write, bool stencil_enable,
                       bool stencil_writes_nothing) {
  return N5SeftFamily(ps) && !depth_enable && !depth_write && stencil_enable && stencil_writes_nothing;
}
// (The exactness argument: the module has no storage writes.) An EFT module S-EFT may use - it parsed
// (quest_nfg::SpirvFsScan), has no side effect (image writes, atomics, storage / PSB stores) and writes no FragDepth
// / FragStencilRef. The GS caches it per module index in NativeShader::n5_seft_pure (sun family only).
inline bool N5SeftModulePure(bool valid, bool side, bool depth_write) { return valid && !side && !depth_write; }
// GetOrCreatePipeline's pixel_variant is 0 (stock) or 2 (override); the pipeline binds index variant or variant + 1
// (late): both must be pure.
inline bool N5SeftPureVariant(uint8_t pure_bits, uint32_t pixel_variant) {
  return pixel_variant < 3 && (pure_bits >> pixel_variant & 3u) == 3u;
}
// O-SEFT's per-sample proof: A must have bound an early-tests pipeline, B the late one, and B's pipeline key must
// equal A's but for early_fragment_tests (same nd_light_variant, state, formats ...). Anything else makes the sample
// INVALID with this reason (a FAIL may then never be read as an exactness break).
enum N5Facts : uint8_t {
  kFactsOk = 0, kFactsAUnseen, kFactsBUnseen, kFactsAUnknown, kFactsBUnknown, kFactsALate, kFactsBEarly, kFactsKeyDiff,
  kFactsCount
};
inline constexpr const char* kFactsNames[kFactsCount] = {"ok",     "a_unseen", "b_unseen", "a_unknown",
                                                         "b_unknown", "a_late", "b_early",  "key_diff"};
inline N5Facts N5SeftFactsVerdict(bool a_seen, bool a_found, bool a_eft, bool b_seen, bool b_found, bool b_eft,
                                  bool keys_equal_but_eft) {
  if (!a_seen) return kFactsAUnseen;
  if (!b_seen) return kFactsBUnseen;
  if (!a_found) return kFactsAUnknown;
  if (!b_found) return kFactsBUnknown;
  if (!a_eft) return kFactsALate;
  if (b_eft) return kFactsBEarly;
  return keys_equal_but_eft ? kFactsOk : kFactsKeyDiff;
}

// O-SEFT ("S-EFT oracle"): A = the real (EFT) sun draw into the real HDR target; B = the same draw replayed with the
// stock LATE module into twins seeded from the real HDR / depth-stencil just before A; both eyes, byte compare.
// Control (gta4_quest_n5_neg 1): B replays with stencil reference 2 (EQUAL ref 1 mask 1 -> the complement): it must
// differ (CONTROL_OK); no difference = CONTROL_BLIND (the compare is blind).
struct N5Diff {
  uint64_t px = 0, diff = 0;
  int64_t first = -1;  // first differing pixel index (y * w + x)
  uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // bbox of the differing pixels (inclusive)
};
inline N5Diff N5CompareImages(const uint8_t* a, const uint8_t* b, uint32_t w, uint32_t h, uint32_t bpp) {
  N5Diff d;
  if (!a || !b || !w || !h || !bpp) return d;
  d.px = uint64_t(w) * h;
  d.x0 = w;
  d.y0 = h;
  for (uint32_t y = 0; y < h; ++y) {
    const size_t row = size_t(y) * w * bpp;
    if (std::memcmp(a + row, b + row, size_t(w) * bpp) == 0) continue;
    for (uint32_t x = 0; x < w; ++x) {
      const size_t o = row + size_t(x) * bpp;
      if (std::memcmp(a + o, b + o, bpp) == 0) continue;
      if (d.first < 0) d.first = int64_t(y) * w + x;
      ++d.diff;
      d.x0 = std::min(d.x0, x);
      d.y0 = std::min(d.y0, y);
      d.x1 = std::max(d.x1, x);
      d.y1 = std::max(d.y1, y);
    }
  }
  if (!d.diff) d.x0 = d.y0 = 0;
  return d;
}
enum N5Verdict : uint8_t { kVPass = 0, kVFail, kVControlOk, kVControlBlind, kVInvalid, kVCount };
inline constexpr const char* kVerdictNames[kVCount] = {"PASS", "FAIL", "CONTROL_OK", "CONTROL_BLIND", "INVALID"};
inline N5Verdict N5SeftVerdict(const N5Diff& d, bool control) {
  if (!d.px) return kVInvalid;
  if (control) return d.diff ? kVControlOk : kVControlBlind;
  return d.diff ? kVFail : kVPass;
}
struct N5Tally {
  uint64_t n[kVCount] = {};
  uint64_t eye[2] = {};
  // (the verdicts that prove something, per eye - run_validate requires them on BOTH eyes)
  uint64_t pass_eye[2] = {}, ok_eye[2] = {};
  void Add(N5Verdict v, uint32_t e) {
    ++n[v];
    if (e < 2) {
      ++eye[e];
      if (v == kVPass) ++pass_eye[e];
      if (v == kVControlOk) ++ok_eye[e];
    }
  }
  // "P/F/OK/BLIND/INVALID,L<all>,R<all>,pass=L:R,ok=L:R"
  std::string Text() const {
    return std::to_string(n[kVPass]) + "/" + std::to_string(n[kVFail]) + "/" + std::to_string(n[kVControlOk]) + "/" +
           std::to_string(n[kVControlBlind]) + "/" + std::to_string(n[kVInvalid]) + ",L" + std::to_string(eye[0]) +
           ",R" + std::to_string(eye[1]) + ",pass=" + std::to_string(pass_eye[0]) + ":" + std::to_string(pass_eye[1]) +
           ",ok=" + std::to_string(ok_eye[0]) + ":" + std::to_string(ok_eye[1]);
  }
};

// ---- the lamp role scan ("Plan") -------------------------------------------------------------------------------
enum class N5Kind : uint8_t { kOther = 0, kDraw, kMarker };
enum class N5Role : uint8_t { kOther = 0, kMark, kContrib, kGlobal };
// The fixed-state verdict of a pair against R2 1.2 (nd_la.inc NdLaDropMark's checks, in its order). The stencil-
// pattern verdicts (mark_* / light_stencil / light_ops / light_depth / geom) may leave a residue.
enum N5State : uint8_t {
  kStOk = 0,
  kStMarkStencil, kStMarkFunc, kStMarkOps, kStMarkZfail, kStMarkDepth, kStMarkCull, kStMarkColour,
  kStLightStencil, kStLightOps, kStLightDepth, kStGeom,
  kStLightBlend, kStLightAlpha,  // (gate the replacement only; no residue)
  kStCount
};
inline constexpr const char* kStateNames[kStCount] = {
    "ok", "mark_stencil", "mark_func", "mark_ops", "mark_zfail", "mark_depth", "mark_cull", "mark_colour",
    "light_stencil", "light_ops", "light_depth", "geom", "light_blend", "light_alpha"};
inline bool N5StateResidue(uint8_t st) { return st != kStOk && st != kStLightBlend && st != kStLightAlpha; }
// The fixed state the check reads (filled from NativeFixedFunctionState by the renderer, from scratch by the tests).
struct N5Fixed {
  bool stencil_enable = false, two_sided = false;
  uint32_t func = 0, ccw_func = 0, pass = 0, fail = 0, zfail = 0, ccw_pass = 0, ccw_fail = 0, ccw_zfail = 0;
  uint32_t ref = 0, mask = 0, wmask = 0;
  bool depth_enable = false, depth_write = false;
  uint32_t depth_func = 0, cull = 0;
  uint32_t colour_write = 0;  // the target's colour write mask
  uint32_t blend0 = 0;        // raw Xenos blend control of RT0
  bool alpha_test = false, a2c = false;
  uint64_t geom = 0;          // clip space / user clip planes / viewport / depth bias (equal across the pair)
};
inline constexpr uint32_t kCmpLess = 1, kCmpNotEqual = 5, kCmpGequal = 6, kCmpAlways = 7;
inline constexpr uint32_t kStKeep = 0, kStReplace = 2, kStIncrWrap = 6, kStDecrWrap = 7;
inline uint8_t N5PairState(const N5Fixed& m, const N5Fixed& f) {
  if (!m.stencil_enable || !m.two_sided) return kStMarkStencil;
  if (m.func != kCmpAlways || m.ccw_func != kCmpAlways) return kStMarkFunc;
  if (m.pass != kStKeep || m.fail != kStKeep || m.ccw_pass != kStKeep || m.ccw_fail != kStKeep) return kStMarkOps;
  if ((m.zfail != kStIncrWrap && m.zfail != kStDecrWrap) || (m.ccw_zfail != kStIncrWrap && m.ccw_zfail != kStDecrWrap))
    return kStMarkZfail;
  if (!m.depth_enable || m.depth_func != kCmpGequal || m.depth_write) return kStMarkDepth;
  if (m.cull != 0 && m.cull != 4) return kStMarkCull;
  if (m.colour_write != 0) return kStMarkColour;
  if (!f.stencil_enable || f.two_sided || f.func != kCmpNotEqual || (f.ref & 0xFFu) != 0xFFu ||
      (f.mask & 0xFFu) != 0xFFu || (f.wmask & 0xFFu) != 0xFFu)
    return kStLightStencil;
  if (f.pass != kStReplace || f.fail != kStKeep || f.zfail != kStKeep) return kStLightOps;
  if (!f.depth_enable || f.depth_func != kCmpLess || f.depth_write) return kStLightDepth;
  if (m.geom != f.geom) return kStGeom;
  // ONE / ONE / ADD for colour and alpha (Xenos blend control: src 1, op 0, dst 1)
  const uint32_t b = f.blend0;
  if ((b & 0x1Fu) != 1u || (b >> 5 & 7u) != 0u || (b >> 8 & 0x1Fu) != 1u || (b >> 16 & 0x1Fu) != 1u ||
      (b >> 21 & 7u) != 0u || (b >> 24 & 0x1Fu) != 1u)
    return kStLightBlend;
  if (f.alpha_test || f.a2c) return kStLightAlpha;
  return kStOk;
}

// The clip class of a pair (nd_la.inc NdLaClipOfVs1): equal = mark and contribution clamp alike (C3 holds), slab =
// neither draw is clipped by either depth plane (the clamp is an identity: C3 holds); high_ok = the mesh crosses the
// near plane (the high side under reverse Z) with window_max 1; low / high / regs / unknown may leave a residue. (the
// C3 stencil wrap fix) high_ok is a residue source too, refused (why clip) and latched, unless gta4_quest_n5_clip_high
// 1 (the rule; the DEFAULT - its rare 1 px stencil-only difference is not counted by the tolerance; 0 = the strict
// opt-in arm): the mark (depth clamp 1) is not z-clipped at the near plane while its contribution (clamp 0) is, so the
// two draws' far faces rasterize with edge / depth plane equations a few ULPs apart. On the curve where the mesh meets
// the scene a px can be counted by the mark (far face z-fails GEQUAL: INCR_WRAP 0xFF -> 0x00) and not restored by the
// contribution (its far-face fragment fails
// LESS: no REPLACE), so the title leaves 0x00 where the native L (which skips both draws) leaves 0xFF - the device's 1 px
// O-N5 stencil FAIL at (627,984), 4 runs of 4. The depth funcs alone cannot do it (GEQUAL failing and LESS passing are
// the same test), the clamp mismatch on a near-plane-crossing mesh can.
// clip_high: the control's rule (high_ok admitted, no source). The default (false) is the strict rule; it is also the
// superset every laziness predicate uses (N5IncFrame::Add / N5RedoFacts / N5ApplyFacts / n5.inc N5FactsOf compute the
// footprint wherever either rule reads it), so only the scan reads the cvar (N5ScanIn::clip_high).
enum N5Clip : uint8_t { kClipNone = 0, kClipEqual, kClipSlab, kClipHighOk, kClipLow, kClipHigh, kClipRegs, kClipUnknown,
                        kClipCount };
inline constexpr const char* kClipNames[kClipCount] = {"none", "equal", "slab", "high_ok", "low", "high", "regs",
                                                       "unknown"};
inline bool N5ClipAdmitted(uint8_t c, bool clip_high = false) {
  return c == kClipEqual || c == kClipSlab || (clip_high && c == kClipHighOk);
}
inline bool N5ClipResidue(uint8_t c, bool clip_high = false) {
  return c == kClipLow || c == kClipHigh || c == kClipRegs || c == kClipUnknown || (!clip_high && c == kClipHighOk);
}
// The class of a clamp-mismatched pair from NdLaClipOfVs1 on the mark's registers and the mark's viewport depth range
// (n5.inc N5FactsOf; factored out unchanged for the host test). Low = the far plane (z_ndc 0 under reverse Z, the
// viewport's min > max), high = the near plane; high_ok needs window_max 1.
inline uint8_t N5ClipClassOf(const quest_ndla::NdLaClip& clip, float min_depth, float max_depth) {
  if (!clip.ok) return kClipUnknown;
  const bool low_is_g = !(max_depth < min_depth);
  const bool low_safe = low_is_g ? clip.low_safe : clip.high_safe;
  const bool high_safe = low_is_g ? clip.high_safe : clip.low_safe;
  const float window_max = std::clamp(std::max(min_depth, max_depth), 0.0f, 1.0f);
  if (!low_safe) return kClipLow;
  if (high_safe) return kClipSlab;
  return window_max >= 1.0f ? kClipHighOk : kClipHigh;
}

// ---- the point-lamp k ------------------------------------------------
// gta4_quest_n5_clip_k: the |u| bound NdLaClipOfVs1 uses on the POINT path (c208.x not 2 / 4) for a vs1 -> vs3 pair.
// >= 2 (kNdLaPointKLegacy): the earlier bound for every pair (the control: today's share; no mesh check). Below 2 (the
// default kNdLaPointKTight = 1 + 1e-5): that k for a pair whose mark AND contribution position streams were checked
// (quest_ndla::NdLaMeshCheckBE: every record in the domain, model worst |u| <= kNdLaPointUBound); a stream that cannot
// be checked keeps 2 (today's rule); a stream that FAILS the check (out of the domain: no bound holds, not even 2)
// makes the pair kClipUnknown (refused, a residue source) - fail closed. Values below kNdLaPointKTight are raised to
// it, NaN reads as 2. The cone paths are unchanged. The snapshot is per frame (N5IncFrame::point_k): the worker's list
// and the recorder's walk of one frame use the same k, so the self-check compares like with like.
enum N5KMode : uint8_t { kN5KNone = 0, kN5KLoose, kN5KTight, kN5KUnverified, kN5KBad, kN5KCount };
inline constexpr const char* kN5KModeNames[kN5KCount] = {"none", "loose", "tight", "unv", "bad"};
inline double N5PointKOf(double cvar) {
  if (!(cvar == cvar)) return quest_ndla::kNdLaPointKLegacy;
  return std::max(cvar, quest_ndla::kNdLaPointKTight);
}
// The pair's k from the frame's snapshot and the two streams' verdicts (quest_ndla::NdLaMeshVerdict); mode out.
inline double N5PairPointK(double point_k, uint8_t mark_mesh, uint8_t con_mesh, uint8_t& mode) {
  if (!(point_k < quest_ndla::kNdLaPointKLegacy)) {
    mode = kN5KLoose;
    return point_k == point_k ? point_k : quest_ndla::kNdLaPointKLegacy;
  }
  if (mark_mesh == quest_ndla::kMeshBad || con_mesh == quest_ndla::kMeshBad) {
    mode = kN5KBad;
    return quest_ndla::kNdLaPointKLegacy;
  }
  if (mark_mesh == quest_ndla::kMeshOk && con_mesh == quest_ndla::kMeshOk) {
    mode = kN5KTight;
    return std::max(point_k, quest_ndla::kNdLaPointKTight);
  }
  mode = kN5KUnverified;
  return quest_ndla::kNdLaPointKLegacy;
}

// One command of the frame as the scan reads it.
inline constexpr uint32_t kN5NoIndex = UINT32_MAX;
struct N5Cmd {
  N5Kind kind = N5Kind::kOther;
  N5Role role = N5Role::kOther;
  uint64_t vs = 0, ps = 0;
  bool occ_next = true;       // mark: the next draw is a contribution of the same light occurrence
  uint8_t state = kStOk;      // pair verdict (on the CONTRIBUTION: N5PairState(its mark, it))
  uint8_t clip = kClipEqual;  // pair clip class (on the contribution)
  bool writes_hdr = false;    // a draw writing the HDR target's colour (sun_adjacent)
  bool light_phase = true;    // NfgPlan said Light (the census cross-check; the planner's own range otherwise)
  // (N5 session-0 fixes) the compact list of the dry run / L (N5CmdSink): `index` = the frame's command index
  // (kN5NoIndex: the position in the list, as the full list of the census and the tests); `sep` = a separator entry
  // folding a run of non-marker commands that are no lamp-role draw and no carrier candidate (`draws` of them draws).
  // The scan reads a separator as one non-marker command (it breaks pairing and adjacency) and counts its draws as
  // in-block others (their PS hashes are not tallied: inblock_ps is a census field, the census builds the full list).
  uint32_t index = kN5NoIndex;
  bool sep = false;
  uint32_t draws = 0;
  // the pair's conservative screen footprint (on the contribution; on an unpaired mark: its own): the NDC rect x0, y0,
  // x1, y1 of both eyes (N5NdcBall of the mark's and the contribution's mesh balls), `geom` = the mark's clip-space /
  // viewport hash (footprints compare only under the same viewport). fp_ok false: unknown.
  bool fp_ok = false;
  float fp[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  uint64_t geom = 0;
};

// ---- the compact command list (the plan cost) -----------------------------------------------------------------
// The dry run / L plan read ~2 x pairs entries instead of every command of the frame: markers are dropped (the scan skips
// them anyway), a lamp-role draw (mark / contribution / global) and a carrier candidate (a sun-family vs0 draw) are kept
// with their command index, and every other run of commands becomes one separator. N5Scan on the compact list equals
// N5Scan on the full list in everything but inblock_ps (host-tested: TestCompactEquivalence).
// The command walk (N5BuildCmds) touches every frame command - 3 lines of a ~4 KB pooled command (the type, the
// pipeline snapshot pointer, the lighting role) and the snapshot, a chain of dependent cache misses: it prefetches
// those command lines kN5WalkPrefetch entries ahead and the snapshot kN5WalkPrefetch / 2 ahead (that command's line has
// arrived by then). A hint: what the walk reads and builds is unchanged (host-tested: TestPlanCost builds the same plan
// with it).
inline constexpr size_t kN5WalkPrefetch = 16;
inline void N5Prefetch(const void* p) {
#if defined(_MSC_VER) && !defined(__clang__)
  _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T1);  // (the MSVC x64 host build; the device is clang)
#else
  __builtin_prefetch(p, 0, 1);
#endif
}
inline bool N5KeepInCompact(const N5Cmd& x) {
  return x.kind == N5Kind::kDraw && (x.role != N5Role::kOther || (N5SeftFamily(x.ps) && x.vs == kNdGmVs0));
}
struct N5CmdSink {
  std::vector<N5Cmd>* out = nullptr;
  bool compact = true;  // false: every command kept (the census; index = the position)
  void Add(const N5Cmd& x, uint32_t index) {
    if (!compact) {
      out->push_back(x);
      out->back().index = index;
      return;
    }
    if (x.kind == N5Kind::kMarker) return;
    if (N5KeepInCompact(x)) {
      out->push_back(x);
      out->back().index = index;
      return;
    }
    const bool draw = x.kind == N5Kind::kDraw;
    if (!out->empty() && out->back().sep) {
      out->back().draws += draw ? 1u : 0u;
      out->back().writes_hdr = out->back().writes_hdr || (draw && x.writes_hdr);
      return;
    }
    N5Cmd s;
    s.kind = N5Kind::kOther;
    s.sep = true;
    s.index = index;
    s.draws = draw ? 1u : 0u;
    s.writes_hdr = draw && x.writes_hdr;
    out->push_back(s);
  }
};
inline void N5Compact(const std::vector<N5Cmd>& full, std::vector<N5Cmd>& out) {
  out.clear();
  N5CmdSink sink{&out, true};
  for (size_t i = 0; i < full.size(); ++i) sink.Add(full[i], full[i].index == kN5NoIndex ? uint32_t(i) : full[i].index);
}

// ---- the footprint of a lamp mesh (the spatial residue latch) --------------------------------------------------
// The NDC rect (x0, y0, x1, y1; y as the device sees it: the VS negates clip y) of the world ball |P - c| <= r through the
// row-vector WVP c8..c11 (clip_j = P.x c8.j + P.y c9.j + P.z c10.j + c11.j), for BOTH eyes: the right eye adds the clip
// offset (o0, +-o1) before the divide (n5_list.h N5BoundLamp's model), so its NDC shift is at most |o| / w_min; the shift
// is taken 1.25 x and in both signs (the eye block read at plan time may be the previous frame's), plus kN5FpMargin for
// the VS half-pixel offsets and raster rounding. false: w <= kN5FpWNear somewhere on the ball or a value is not finite
// (the footprint is unbounded: unknown).
// The rect is the BALL's own projection, no longer its bounding box's (N5NdcBox, the bound, kept for the host test):
// the box reaches sqrt(3) r towards the eye, so a lamp ball well in front of the camera often had a box corner behind
// it (unbounded: the residue latch then latched the rest of the frame), and its rect was wider. The ball is the bound
// the planner's argument uses (the mesh lies inside it, NdLaClipOfVs1's radius), so this is the same rule with a
// tighter, still conservative footprint: N5NdcBallRaw (w_min, the exact extremes of x / w and y / w over the ball)
// + N5NdcShift (the eye shift and the margin). The plan applies the shift itself (the right eye's offset is read at plan
// time) to the raw rects the producer computed (N5PairFacts).
inline constexpr double kN5FpMargin = 0.01;
inline constexpr double kN5FpWNear = 1e-3;
// raw = {x0, y0, x1, y1, w_min}: x / w and -y / w over |P - c| <= r, before the eye shift and the margin.
// x / w <= X on the ball <=> (X w_c - x_c) - r |X a_w - a_x| >= 0 (a_x, a_w: the gradients of clip x and w): the extremes
// are the roots of A X^2 - 2 B X + C = 0, A = w_c^2 - r^2 |a_w|^2 = w_min (w_c + r |a_w|) > 0, B = w_c x_c - r^2 a_x.a_w,
// B^2 - A C = r^2 (|w_c a_x - x_c a_w|^2 - r^2 |a_x x a_w|^2), evaluated in that form and inflated by 1e-9 of its terms'
// size (a wider range: conservative against the rounding of the difference).
inline bool N5NdcBallRaw(const float m[16], const double c[3], double r, double raw[5]) {
  if (!(r >= 0.0) || !std::isfinite(r)) return false;
  const double ax[3] = {m[0], m[4], m[8]}, ay[3] = {m[1], m[5], m[9]}, aw[3] = {m[3], m[7], m[11]};
  const auto dot = [](const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  const double xc = dot(ax, c) + double(m[12]), yc = dot(ay, c) + double(m[13]), wc = dot(aw, c) + double(m[15]);
  const double nw = std::sqrt(dot(aw, aw));
  const double wmin = wc - r * nw;
  if (!(wmin > kN5FpWNear) || !std::isfinite(xc) || !std::isfinite(yc) || !std::isfinite(wmin)) return false;
  const double a2 = wmin * (wc + r * nw);
  const auto range = [&](const double a[3], double vc, double& lo, double& hi) {
    const double b = wc * vc - r * r * dot(a, aw);
    const double d[3] = {wc * a[0] - vc * aw[0], wc * a[1] - vc * aw[1], wc * a[2] - vc * aw[2]};
    const double x[3] = {a[1] * aw[2] - a[2] * aw[1], a[2] * aw[0] - a[0] * aw[2], a[0] * aw[1] - a[1] * aw[0]};
    const double t1 = r * r * dot(d, d), t2 = r * r * r * r * dot(x, x);
    const double s = std::sqrt(std::max(0.0, t1 - t2) + 1e-9 * (t1 + t2));
    lo = (b - s) / a2;
    hi = (b + s) / a2;
  };
  double xl, xh, yl, yh;
  range(ax, xc, xl, xh);
  range(ay, yc, yl, yh);
  raw[0] = xl;
  raw[1] = -yh;  // (y_ndc = -clip y / w)
  raw[2] = xh;
  raw[3] = -yl;
  raw[4] = wmin;
  for (int k = 0; k < 5; ++k)
    if (!std::isfinite(raw[k])) return false;
  return true;
}
inline bool N5NdcShift(const double raw[5], float o0, float o1, float out[4]) {
  const double sx = 1.25 * std::fabs(double(o0)) / raw[4] + kN5FpMargin;
  const double sy = 1.25 * std::fabs(double(o1)) / raw[4] + kN5FpMargin;
  if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
  out[0] = float(raw[0] - sx);
  out[1] = float(raw[1] - sy);
  out[2] = float(raw[2] + sx);
  out[3] = float(raw[3] + sy);
  // (float rounding outward: one ulp of the larger magnitude is far below the margin)
  return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]) && std::isfinite(out[3]);
}
inline bool N5NdcBall(const float m[16], const double c[3], double r, float o0, float o1, float out[4]) {
  double raw[5];
  return N5NdcBallRaw(m, c, r, raw) && N5NdcShift(raw, o0, o1, out);
}
// The coarse bound (the ball's bounding box; false when a box corner has w <= kN5FpWNear): host-test reference only.
inline bool N5NdcBox(const float m[16], const double c[3], double r, float o0, float o1, float out[4]) {
  if (!(r >= 0.0) || !std::isfinite(r)) return false;
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300, wmin = 1e300;
  for (int k = 0; k < 8; ++k) {
    const double p[3] = {c[0] + ((k & 1) ? r : -r), c[1] + ((k & 2) ? r : -r), c[2] + ((k & 4) ? r : -r)};
    const double cx = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
    const double cy = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
    const double w = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
    if (!(w > kN5FpWNear) || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(w)) return false;
    const double nx = cx / w, ny = -cy / w;
    x0 = std::min(x0, nx);
    y0 = std::min(y0, ny);
    x1 = std::max(x1, nx);
    y1 = std::max(y1, ny);
    wmin = std::min(wmin, w);
  }
  const double sx = 1.25 * std::fabs(double(o0)) / wmin + kN5FpMargin;
  const double sy = 1.25 * std::fabs(double(o1)) / wmin + kN5FpMargin;
  if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
  out[0] = float(x0 - sx);
  out[1] = float(y0 - sy);
  out[2] = float(x1 + sx);
  out[3] = float(y1 + sy);
  // (float rounding outward: one ulp of the larger magnitude is far below the margin)
  return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]) && std::isfinite(out[3]);
}
inline void N5FpUnion(float a[4], const float b[4]) {
  a[0] = std::min(a[0], b[0]);
  a[1] = std::min(a[1], b[1]);
  a[2] = std::max(a[2], b[2]);
  a[3] = std::max(a[3], b[3]);
}
inline bool N5FpOverlap(const float a[4], const float b[4]) {
  return !(a[2] < b[0] || b[2] < a[0] || a[3] < b[1] || b[3] < a[1]);
}

// ---- the incremental command list (the plan cost) ---------------------------------------------------------------
// The whole plan on the recorder costs ~0.5 ms: the walk over every frame command (~2000-3700, a chain of misses into
// pooled 4 KB commands) and the pair verdicts' register reads on the recorder. N5IncFrame builds the same compact list
// ONE COMMAND AT A TIME where the commands are produced (the render worker's retain_assembled, the command's lines in
// cache) together with each pair's facts (state, clip class, the raw footprints): the recorder's plan then only checks
// the list against its command array, applies the eye shift / the spatial latch's footprint rule (N5ApplyFacts) and
// scans. The recorder's own walk (the fallback, the census and the self-check) feeds the SAME builder from the frame's
// array, so the two can only differ through their inputs (the host test compares both with the old lookahead walk on
// random frames: TestIncremental).
// Pairing as nd_la.inc NdLaDropMark / the walk: a mark waits for its next non-marker command; that command decides its
// occ_next (same light occurrence, stencil setup expected) and, when it is a contribution draw, the pair.
enum N5FpSrc : uint8_t { kN5FpUnread = 0, kN5FpUnbounded, kN5FpKnown };
struct N5ClipDiag {  // (NdLaClipOfVs1's numbers of a clip-low pair, for the "n5 clip-low" lines)
  float type = 0.0f, min_depth = 0.0f, max_depth = 0.0f;
  double s = 0, k = 0, radius = 0, w_centre = 0, g_min = 0, g_slack = 0, h_min = 0, h_slack = 0;
};
struct N5PairFacts {
  uint32_t mark = kN5NoIndex, con = kN5NoIndex;  // the pair's entries in the list
  uint8_t state = kStOk;                         // N5PairState(mark, contribution)
  uint8_t clip = kClipEqual;                     // the clip class (kClipEqual without clip: the census)
  uint8_t fp = kN5FpUnread;                      // the footprint: unread registers / unbounded / known (m, c)
  bool redo = false;  // the producer could not read a register bank here: the plan recomputes the pair (exact)
  bool cone = false;  // clip low on a cone mesh (types 2 / 4)
  bool src_seen = false;  // (a residue source earlier in the frame when the facts were taken: facts_of's argument)
  uint64_t geom = 0;  // the mark's clip-space / viewport hash (N5Fixed::geom)
  double m[5] = {0, 0, 0, 0, 0}, c[5] = {0, 0, 0, 0, 0};  // N5NdcBallRaw of the mark's / the contribution's ball
  N5ClipDiag diag;                                         // (clip low only)
  // the point-path k this pair's clip class used (N5KMode; kN5KNone: no class computed) and the class under the other k
  // (diagnostic only, never read by the scan: under a tight k the class with 2, under 2 the class with the tight k on a
  // checked mesh; = clip where there is no other k)
  uint8_t kmode = kN5KNone;
  uint8_t clip_alt = kClipEqual;
};
struct N5IncFrame {
  std::vector<N5Cmd> cmds;         // the list (compact: N5CmdSink; else every command)
  std::vector<const void*> ptrs;   // per entry: its command (a separator: its first command)
  std::vector<N5PairFacts> facts;  // per pair, in list order
  uint32_t n = 0;                  // commands added
  uint32_t mark = kN5NoIndex;      // the entry of a mark waiting for its next non-marker command
  const void* mark_cmd = nullptr;
  bool compact = true;
  bool src_seen = false;  // a residue source earlier in the frame (an unpaired mark, a residue-capable pair)
  // the frame's point-lamp k snapshot (N5PointKOf(gta4_quest_n5_clip_k)), set by whoever starts the list (the worker
  // at its swap, the recorder's walk); Reset keeps it
  double point_k = quest_ndla::kNdLaPointKLegacy;
  void Reset(bool compact_list) {
    cmds.clear();
    ptrs.clear();
    facts.clear();
    n = 0;
    mark = kN5NoIndex;
    mark_cmd = nullptr;
    compact = compact_list;
    src_seen = false;
  }
  // x: the command as N5BuildCmds classifies it (kind / role / vs / ps); occ(mark_cmd, cmd): the occurrence test;
  // facts_of(mark_cmd, cmd, mark entry, contribution entry, src_seen) -> N5PairFacts (mark / con are filled in here).
  // The footprint is needed only where N5ApplyFacts reads it - on a residue source and on every pair after the first
  // source (src_seen) - so facts_of computes it only there (the walk's laziness: the same pairs, the same counters).
  template <typename OccFn, typename FactsFn>
  void Add(const N5Cmd& x, const void* cmd, OccFn&& occ, FactsFn&& facts_of) {
    const uint32_t index = n++;
    const size_t before = cmds.size();
    N5CmdSink sink{&cmds, compact};
    if (x.kind == N5Kind::kMarker) {  // (skipped by the occurrence test; the full list keeps it)
      sink.Add(x, index);
      if (cmds.size() != before) ptrs.push_back(cmd);
      return;
    }
    uint32_t pair_mark = kN5NoIndex;
    if (mark != kN5NoIndex) {
      const bool o = occ(mark_cmd, cmd);
      cmds[mark].occ_next = o;
      if (o && x.kind == N5Kind::kDraw && x.role == N5Role::kContrib) pair_mark = mark;
      else src_seen = true;  // (an unpaired mark: a source of unknown footprint)
      mark = kN5NoIndex;
    }
    sink.Add(x, index);
    if (cmds.size() != before) ptrs.push_back(cmd);
    if (pair_mark != kN5NoIndex) {
      facts.push_back(facts_of(mark_cmd, cmd, cmds[pair_mark], cmds.back(), src_seen));
      N5PairFacts& f = facts.back();
      f.mark = pair_mark;
      f.con = uint32_t(cmds.size() - 1);
      f.src_seen = src_seen;
      if (N5StateResidue(f.state) || N5ClipResidue(f.clip)) src_seen = true;
    }
    if (x.kind == N5Kind::kDraw && x.role == N5Role::kMark) {
      mark = uint32_t(cmds.size() - 1);  // (a mark is always an entry of its own)
      mark_cmd = cmd;
    }
  }
  // The producer's fast path for a command that is no marker, no lamp-role draw and no carrier candidate
  // (!N5KeepInCompact) when it only extends the separator before it (compact, no mark waiting): Add's result for it.
  // false: not applicable, call Add.
  bool AddFolded(bool draw) {
    if (!compact || mark != kN5NoIndex || cmds.empty() || !cmds.back().sep) return false;
    ++n;
    cmds.back().draws += draw ? 1u : 0u;
    return true;
  }
  // The frame's end: a mark still waiting has no next command (occ_next false).
  void Close() {
    if (mark != kN5NoIndex) {
      cmds[mark].occ_next = false;
      src_seen = true;
    }
    mark = kN5NoIndex;
    mark_cmd = nullptr;
  }
};
// A list whose producer left a pair to the plan (facts.redo: a register bank it could not resolve): every pair's facts
// again, in list order, with the running src_seen - past a redo the producer's laziness chain is not trusted (its facts
// stopped before the clip class). facts_of as for Add, here with the plan's own register reads.
template <typename FactsFn>
inline void N5RedoFacts(N5IncFrame& f, FactsFn&& facts_of) {
  bool seen = false;
  size_t k = 0;
  for (uint32_t i = 0; i < f.cmds.size(); ++i) {
    if (f.cmds[i].kind != N5Kind::kDraw || f.cmds[i].role != N5Role::kMark) continue;
    if (k < f.facts.size() && f.facts[k].mark == i) {
      N5PairFacts& x = f.facts[k++];
      const uint32_t con = x.con;
      x = facts_of(f.ptrs[i], f.ptrs[con], f.cmds[i], f.cmds[con], seen);
      x.mark = i;
      x.con = con;
      x.src_seen = seen;
      if (N5StateResidue(x.state) || N5ClipResidue(x.clip)) seen = true;
    } else {
      seen = true;  // (an unpaired mark)
    }
  }
  f.src_seen = seen;
}
// The list against the recorder's command array: every entry's command where its index says (a frame assembled in
// another order, a restart, a partial frame -> false: the plan walks itself).
template <typename Cmd>
inline bool N5IncMatches(const N5IncFrame& f, const std::vector<Cmd*>& commands) {
  if (f.n != commands.size() || f.ptrs.size() != f.cmds.size() || f.mark != kN5NoIndex) return false;
  for (size_t k = 0; k < f.cmds.size(); ++k) {
    const uint32_t i = f.cmds[k].index;
    if (i >= commands.size() || static_cast<const void*>(commands[i]) != f.ptrs[k]) return false;
  }
  return true;
}
// Field-by-field equality of two lists and their facts (the self-check: the producer's list against the recorder's
// walk). -1 equal, else the first differing field (kN5IncFieldNames).
inline constexpr const char* kN5IncFieldNames[] = {"n",     "size",  "kind", "role", "vs",    "ps",   "occ",  "index",
                                                   "sep",   "draws", "ptr",  "facts", "fmark", "fcon", "state", "clip",
                                                   "fp",    "redo",  "cone", "geom",  "rect",  "diag", "pointk", "kmode",
                                                   "alt"};
inline int N5IncEqual(const N5IncFrame& a, const N5IncFrame& b) {
  if (a.n != b.n) return 0;
  if (a.cmds.size() != b.cmds.size() || a.ptrs.size() != b.ptrs.size()) return 1;
  for (size_t k = 0; k < a.cmds.size(); ++k) {
    const N5Cmd &x = a.cmds[k], &y = b.cmds[k];
    if (x.kind != y.kind) return 2;
    if (x.role != y.role) return 3;
    if (x.vs != y.vs) return 4;
    if (x.ps != y.ps) return 5;
    if (x.occ_next != y.occ_next) return 6;
    if (x.index != y.index) return 7;
    if (x.sep != y.sep) return 8;
    if (x.draws != y.draws) return 9;
    if (a.ptrs[k] != b.ptrs[k]) return 10;
  }
  if (a.facts.size() != b.facts.size()) return 11;
  for (size_t k = 0; k < a.facts.size(); ++k) {
    const N5PairFacts &x = a.facts[k], &y = b.facts[k];
    if (x.mark != y.mark) return 12;
    if (x.con != y.con) return 13;
    if (x.state != y.state) return 14;
    if (x.clip != y.clip) return 15;
    if (x.fp != y.fp) return 16;
    if (x.redo != y.redo) return 17;
    if (x.cone != y.cone) return 18;
    if (x.geom != y.geom) return 19;
    if (std::memcmp(x.m, y.m, sizeof(x.m)) != 0 || std::memcmp(x.c, y.c, sizeof(x.c)) != 0) return 20;
    // (bitwise, every float: a NaN viewport depth must not read as a mismatch)
    if (std::memcmp(&x.diag.type, &y.diag.type, sizeof(float)) != 0 ||
        std::memcmp(&x.diag.min_depth, &y.diag.min_depth, sizeof(float)) != 0 ||
        std::memcmp(&x.diag.max_depth, &y.diag.max_depth, sizeof(float)) != 0 ||
        std::memcmp(&x.diag.s, &y.diag.s, 8 * sizeof(double)) != 0)
      return 21;
    if (x.kmode != y.kmode) return 23;
    if (x.clip_alt != y.clip_alt) return 24;
  }
  // the k snapshot (bitwise: the walk of a self-check copies the worker's)
  if (std::memcmp(&a.point_k, &b.point_k, sizeof(double)) != 0) return 22;
  return -1;
}
// The plan's pair verdicts from the facts, in list order (the walk's second loop): the state; with clip, the clip class
// (on_low(facts, contribution entry) for every clip-low pair: the counters / the detail lines) and, where the spatial
// latch reads it (on a residue source and on every pair after the first one: an unpaired mark is a source too), the
// footprint = the union of the two shifted balls (o0 / o1: the right eye's clip offset). false: the facts do not belong
// to this list (never for a list N5IncFrame built).
struct N5FpCount {
  uint64_t known = 0, unbounded = 0, unread = 0;
};
template <typename LowFn>
inline bool N5ApplyFacts(std::vector<N5Cmd>& out, const std::vector<N5PairFacts>& facts, bool with_clip, float o0,
                         float o1, N5FpCount& cnt, LowFn&& on_low) {
  size_t k = 0;
  bool src_seen = false;
  const size_t n = out.size();
  for (size_t i = 0; i < n; ++i) {
    if (out[i].kind != N5Kind::kDraw || out[i].role != N5Role::kMark) continue;
    size_t j = i + 1;
    while (j < n && out[j].kind == N5Kind::kMarker) ++j;
    if (!out[i].occ_next || j >= n || out[j].kind != N5Kind::kDraw || out[j].role != N5Role::kContrib) {
      src_seen = true;  // (an unpaired mark: a source of unknown footprint)
      continue;
    }
    if (k >= facts.size() || facts[k].con != j || facts[k].mark != i) return false;
    const N5PairFacts& f = facts[k++];
    out[j].state = f.state;
    if (!with_clip) {
      out[j].clip = kClipEqual;
      continue;
    }
    out[j].clip = f.clip;
    if (f.clip == kClipLow) on_low(f, out[j]);
    const bool source = N5StateResidue(f.state) || N5ClipResidue(f.clip);
    if (src_seen || source) {
      if (f.fp == kN5FpKnown) {
        float fa[4], fb[4];
        if (N5NdcShift(f.m, o0, o1, fa) && N5NdcShift(f.c, o0, o1, fb)) {
          N5FpUnion(fa, fb);
          out[j].fp_ok = true;
          std::memcpy(out[j].fp, fa, sizeof(fa));
          out[j].geom = f.geom;
          ++cnt.known;
        } else {
          ++cnt.unbounded;
        }
      } else if (f.fp == kN5FpUnbounded) {
        ++cnt.unbounded;
      } else {
        ++cnt.unread;
      }
    }
    if (source) src_seen = true;
  }
  return k == facts.size();
}
// ---- O-N5 stencil diagnostics: which admitted pair of the sample chunk covers a stencil px ------------------
// The d810 stencil term of O-N5 compares the TITLE chunk's stencil after its marks / contributions with the copy taken
// at the chunk head (the N5 draw itself has the stencil off): a difference is a pair that left a byte it touched ( C3).
// n5_cmp.comp records the first differing px (n5_list.h N5StKey); at the sample's head the renderer keeps, per admitted
// pair of the chunk, the facts below (n5_l.inc N5AtHead's stencil-pairs lambda: N5FactsOf with the footprint forced,
// the stencil / depth state of both draws, the list's lamp) and, for a FAIL sample, lists the pairs whose footprint
// holds that px ("n5 l-stencil", N5LOnSlotCompleted's stencil_log). Diagnostics only: nothing here decides an admission
// or a verdict.
struct N5StPair {
  uint32_t pos = 0, pair = 0;      // position in the chunk, plan pair index
  uint32_t mark = 0, contrib = 0;  // command indices
  uint8_t family = 0xFF, mark_vs = 0, contrib_vs = 0;
  uint8_t state = kStOk, clip = kClipEqual;  // the plan's verdicts (admitted: ok / equal, slab, high_ok)
  bool facts = false;                        // N5FactsOf ran at the head (both commands present)
  uint8_t fp = kN5FpUnread;  // the footprint: raw NDC balls m (the mark's mesh) / c (the contribution's)
  uint8_t fclip = kClipEqual;  // the clip class N5FactsOf found at the head (= clip unless the banks changed)
  bool cone = false;
  double m[5] = {0, 0, 0, 0, 0}, c[5] = {0, 0, 0, 0, 0};
  N5Fixed mk, co;       // the mark's / the contribution's stencil and depth state
  bool src_ok = false;  // the list's lamp (the RGB support ball: N5BoundLamp)
  N5LampSrc src;
  // (diagnostics only: the l-cover lamp line's G7 fields) the MARK's VS c208..c215 (mark_ok: read), the sourced
  // insphere of the mark's / the contribution's unit hull (0: not sourced) and the mark's hull itself (the radius
  // along a direction: quest/deferred/nd_la_clip.h NdLaHullRadiusAlong)
  bool mark_ok = false;
  float mark_regs[8][4] = {};
  double hull_mark = 0.0, hull_con = 0.0;
  std::shared_ptr<const quest_ndla::NdLaHull> hull;
  std::shared_ptr<const quest_ndla::NdLaHull> hull_c;  // the contribution's hull (the line's hrc=)
};
// Per pair and eye: which footprint holds the px (box) - the mark's mesh ball, the contribution's, the RGB support.
enum N5StHit : uint8_t {
  kStHitMark = 1u, kStHitCon = 2u, kStHitSup = 4u,  // the footprint holds the px / box
  kStUnkMesh = 8u, kStUnkSup = 16u                  // unknown (unread / unbounded): it may
};
// The px rect (x0, y0, x1, y1; continuous, x0 <= x1, y0 <= y1) of an NDC rect (device y) through the view's viewport.
inline void N5NdcToPx(const N5View& v, const float ndc[4], double px[4]) {
  const double xa = double(v.vx) + (double(ndc[0]) + 1.0) * double(v.vw) * 0.5;
  const double xb = double(v.vx) + (double(ndc[2]) + 1.0) * double(v.vw) * 0.5;
  const double ya = double(v.vy) + (double(ndc[1]) + 1.0) * double(v.vh) * 0.5;
  const double yb = double(v.vy) + (double(ndc[3]) + 1.0) * double(v.vh) * 0.5;
  px[0] = std::min(xa, xb);
  px[2] = std::max(xa, xb);
  px[1] = std::min(ya, yb);
  px[3] = std::max(ya, yb);
}
// A px box [x0, x1] x [y0, y1] (integer px, inclusive) against a continuous rect grown by `margin` px: do the px areas
// overlap.
inline constexpr double kN5StMarginPx = 1.0;
inline bool N5PxBoxOverlap(const double r[4], int32_t x0, int32_t y0, int32_t x1, int32_t y1, double margin) {
  return double(x1) + 1.0 >= r[0] - margin && double(x0) <= r[2] + margin && double(y1) + 1.0 >= r[1] - margin &&
         double(y0) <= r[3] + margin;
}
// The footprints of one pair for `eye` (0 left: no eye shift; 1 right: the view's clip offset o, both signs, as the
// plan's N5NdcShift takes it) as px rects: rects[0] the mark's mesh ball, [1] the contribution's, [2] the RGB support
// (N5BoundLamp; the right eye with the view's o). Return: the kStHit* bits of the valid rects (a full support: the
// whole image).
inline uint8_t N5StPairRects(const N5StPair& p, const N5View& v, uint32_t eye, double rects[3][4]) {
  uint8_t ok = 0;
  const float o0 = eye ? v.o[0] : 0.0f, o1 = eye ? v.o[1] : 0.0f;
  if (p.facts && p.fp == kN5FpKnown) {
    float ndc[4];
    if (N5NdcShift(p.m, o0, o1, ndc)) {
      N5NdcToPx(v, ndc, rects[0]);
      ok |= kStHitMark;
    }
    if (N5NdcShift(p.c, o0, o1, ndc)) {
      N5NdcToPx(v, ndc, rects[1]);
      ok |= kStHitCon;
    }
  }
  if (p.src_ok) {
    N5View ve = v;
    ve.right = eye == 1;
    const N5Bound b = N5BoundLamp(p.src, ve);
    const uint32_t e = eye ? 1u : 0u;
    if (b.ok && b.full) {
      rects[2][0] = rects[2][1] = -1e30;
      rects[2][2] = rects[2][3] = 1e30;
      ok |= kStHitSup;
    } else if (b.ok && b.eye_valid[e]) {
      for (int k = 0; k < 4; ++k) rects[2][k] = b.px[e][k];
      ok |= kStHitSup;
    }
  }
  return ok;
}
// Which footprints of the pair hold the px box (kStHit*), which are unknown (kStUnk*).
inline uint8_t N5StPairHitBox(const N5StPair& p, const N5View& v, uint32_t eye, int32_t x0, int32_t y0, int32_t x1,
                              int32_t y1) {
  double r[3][4];
  const uint8_t ok = N5StPairRects(p, v, eye, r);
  uint8_t h = 0;
  for (uint32_t k = 0; k < 3; ++k)
    if ((ok & (1u << k)) && N5PxBoxOverlap(r[k], x0, y0, x1, y1, kN5StMarginPx)) h |= uint8_t(1u << k);
  if (!(ok & (kStHitMark | kStHitCon))) h |= kStUnkMesh;
  if (!(ok & kStHitSup)) h |= kStUnkSup;
  return h;
}
// The pairs whose footprint may hold the px box: `hits` = a known footprint holds it; `maybe` = no known one does but
// the mesh footprint is unknown (it may).
inline void N5StLookup(const std::vector<N5StPair>& pairs, const N5View& v, uint32_t eye, int32_t x0, int32_t y0,
                       int32_t x1, int32_t y1, std::vector<uint32_t>& hits, std::vector<uint32_t>& maybe) {
  hits.clear();
  maybe.clear();
  for (uint32_t i = 0; i < uint32_t(pairs.size()); ++i) {
    const uint8_t h = N5StPairHitBox(pairs[i], v, eye, x0, y0, x1, y1);
    if (h & (kStHitMark | kStHitCon | kStHitSup)) hits.push_back(i);
    else if (h & kStUnkMesh) maybe.push_back(i);
  }
}
// (the whole-lamp term of the tolerance verdict) per lamp of the sample chunk (the admitted pairs in chunk order, at
// most kN5CmpMaxLamps - 255, D's B list included) the px rect n5_cmp.comp attributes exclusive px by: the union of the
// contribution's mesh ball (the title's light lies inside its raster) and the RGB support (N5's light lies inside it;
// the title's too, the PS gate), grown by kN5StMarginPx; the mark's mesh ball when neither is known. A lamp whose rect
// would be the whole image - nothing known, a footprint that is the image (camera inside, unbounded) or one that covers
// it - gets the
// EMPTY rect: it is left out of the exclusivity test (undecidable itself; the budget judges it), so it never takes the
// exclusive px of the other lamps (one such lamp made every other lamp of its chunk undecidable). That can only turn a
// miss into "alive" (its light, if N5 has it, lands on another lamp's exclusive px), never a working lamp into "lost".
// `words` = one eye's kN5CmpEyeWords: rect words 0 / 1 set, counters 2 / 3 zeroed for k < n. Returns n
// (the push flags' bits 8..15).
// One pair's px rect in eye `eye` (the union above, grown by kN5StMarginPx, clamped; lo / hi as the lamp words; the
// image when nothing is known) - N5WholeLampRects' rect before its image rule (N5DTitleAvoid reads it too).
inline void N5StPairPxRect(const N5StPair& pr, const N5View& v, uint32_t eye, uint32_t w, uint32_t h, uint32_t& lo,
                           uint32_t& hi) {
  double r[3][4];
  const uint8_t ok = N5StPairRects(pr, v, eye, r);
  double u[4] = {1e300, 1e300, -1e300, -1e300};
  bool any = false, full = false;
  const auto add = [&](const double* q) {
    if (q[0] < -1e29) full = true;
    u[0] = std::min(u[0], q[0]);
    u[1] = std::min(u[1], q[1]);
    u[2] = std::max(u[2], q[2]);
    u[3] = std::max(u[3], q[3]);
    any = true;
  };
  if (ok & kStHitCon) add(r[1]);
  if (ok & kStHitSup) add(r[2]);
  if (!any && (ok & kStHitMark)) add(r[0]);
  N5LampRectWords(u, full || !any, kN5StMarginPx, w, h, lo, hi);
}
inline uint32_t N5WholeLampRects(const std::vector<N5StPair>& pairs, const N5View& v, uint32_t eye, uint32_t w,
                                 uint32_t h, uint32_t* words) {
  const uint32_t n = uint32_t(std::min<size_t>(pairs.size(), kN5CmpMaxLamps));
  for (uint32_t k = 0; k < n; ++k) {
    uint32_t* l = words + kCwLampBase + kN5CmpLampStride * k;
    N5StPairPxRect(pairs[k], v, eye, w, h, l[0], l[1]);
    if (N5LampRectIsImage(l[0], l[1], w, h)) {  // (out of the exclusivity test)
      l[0] = kN5LampRectEmptyLo;
      l[1] = kN5LampRectEmptyHi;
    }
    l[2] = l[3] = 0u;
  }
  return n;
}
// c2's choice on an O-N5 sample of live B (no title-avoid rule: with T the title pairs' light is on both sides of the
// compare, so avoiding their rects only narrowed the choice): per B lamp (list position, `lamps` in list order) the px
// of its whole-lamp rect that no other B lamp's rect covers - the px the whole-lamp term counts as that lamp's alone
// (n5_cmp.comp: a px held by exactly one rect) -, per eye with N5WholeLampRects' rects exactly (N5StPairPxRect, an
// unknown / image-wide rect empty: it owns nothing and takes nothing; lamps past kN5CmpMaxLamps have no rect: 0), the
// smaller of the two eyes when the view has a right eye (c2 must show a lamp lost whole on each eye). Exact over the
// rect areas (a coordinate-compressed grid: O(n^2) cells for n rects, no per-px loop).
// the same per eye, with each lamp's rect px (`area`: 0 for an empty, image-wide or unknown rect) and whether the eye
// holds an image-wide / unknown rect (`unk`: such a lamp may light any px, so no rect is ALONE there)
struct N5DExclusiveEyes {
  uint32_t eyes = 0;
  std::vector<uint64_t> ex[2], area[2];
  bool unk[2] = {false, false};
};
inline N5DExclusiveEyes N5DExclusivePxEyes(const std::vector<N5StPair>& lamps, const N5View& v, uint32_t w,
                                           uint32_t h) {
  const uint32_t n = uint32_t(std::min<size_t>(lamps.size(), kN5CmpMaxLamps));
  N5DExclusiveEyes out;
  out.eyes = v.right ? 2u : 1u;
  for (uint32_t eye = 0; eye < out.eyes; ++eye) {
    out.ex[eye].assign(lamps.size(), 0);
    out.area[eye].assign(lamps.size(), 0);
    std::vector<std::array<uint32_t, 4>> r;  // x0, y0, x1 + 1, y1 + 1 (k = index)
    std::vector<uint32_t> ks;
    std::vector<uint32_t> xs, ys;
    for (uint32_t k = 0; k < n; ++k) {
      uint32_t lo = 0, hi = 0;
      N5StPairPxRect(lamps[k], v, eye, w, h, lo, hi);
      if (N5LampRectIsImage(lo, hi, w, h)) out.unk[eye] = true;
      if (N5LampRectIsImage(lo, hi, w, h) || lo == kN5LampRectEmptyLo) continue;
      const uint32_t x0 = lo & 0xFFFFu, y0 = lo >> 16, x1 = (hi & 0xFFFFu) + 1u, y1 = (hi >> 16) + 1u;
      if (x1 <= x0 || y1 <= y0) continue;
      out.area[eye][k] = uint64_t(x1 - x0) * uint64_t(y1 - y0);
      r.push_back({x0, y0, x1, y1});
      ks.push_back(k);
      xs.push_back(x0);
      xs.push_back(x1);
      ys.push_back(y0);
      ys.push_back(y1);
    }
    std::vector<uint64_t> ex(n, 0);
    if (!r.empty()) {
      std::sort(xs.begin(), xs.end());
      xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
      std::sort(ys.begin(), ys.end());
      ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
      const size_t nx = xs.size(), ny = ys.size();
      // 2-D difference arrays of the cover count and of the covering lamps' index sum (a cell covered once: its owner)
      std::vector<int32_t> cnt(nx * ny, 0), ids(nx * ny, 0);
      const auto ix = [&](const std::vector<uint32_t>& a, uint32_t x) {
        return size_t(std::lower_bound(a.begin(), a.end(), x) - a.begin());
      };
      for (size_t i = 0; i < r.size(); ++i) {
        const size_t a0 = ix(xs, r[i][0]), a1 = ix(xs, r[i][2]), b0 = ix(ys, r[i][1]), b1 = ix(ys, r[i][3]);
        const int32_t id = int32_t(ks[i]);
        cnt[b0 * nx + a0] += 1;
        cnt[b0 * nx + a1] -= 1;
        cnt[b1 * nx + a0] -= 1;
        cnt[b1 * nx + a1] += 1;
        ids[b0 * nx + a0] += id;
        ids[b0 * nx + a1] -= id;
        ids[b1 * nx + a0] -= id;
        ids[b1 * nx + a1] += id;
      }
      for (size_t y = 0; y < ny; ++y)
        for (size_t x = 0; x < nx; ++x) {
          const size_t c = y * nx + x;
          if (x) {
            cnt[c] += cnt[c - 1];
            ids[c] += ids[c - 1];
          }
          if (y) {
            cnt[c] += cnt[c - nx];
            ids[c] += ids[c - nx];
          }
          if (x && y) {
            cnt[c] -= cnt[c - nx - 1];
            ids[c] -= ids[c - nx - 1];
          }
        }
      for (size_t y = 0; y + 1 < ny; ++y)
        for (size_t x = 0; x + 1 < nx; ++x) {
          const size_t c = y * nx + x;
          if (cnt[c] == 1 && ids[c] >= 0 && uint32_t(ids[c]) < n)
            ex[size_t(ids[c])] += uint64_t(xs[x + 1] - xs[x]) * uint64_t(ys[y + 1] - ys[y]);
        }
    }
    for (uint32_t k = 0; k < n; ++k) out.ex[eye][k] = ex[k];
  }
  return out;
}
inline std::vector<uint64_t> N5DExclusiveMin(const N5DExclusiveEyes& e) {
  const size_t n = e.eyes ? e.ex[0].size() : 0;
  std::vector<uint64_t> best(n, 0);
  for (uint32_t eye = 0; eye < e.eyes; ++eye)
    for (size_t k = 0; k < n; ++k) best[k] = eye ? std::min(best[k], e.ex[eye][k]) : e.ex[eye][k];
  return best;
}
inline std::vector<uint64_t> N5DExclusivePx(const std::vector<N5StPair>& lamps, const N5View& v, uint32_t w,
                                            uint32_t h) {
  return N5DExclusiveMin(N5DExclusivePxEyes(lamps, v, w, h));
}
// c2's rect neighbours of lamp `k` (list position): 1 for every other lamp that may light a px of k's rect on some eye
// where k's rect is real - its own rect (N5StPairPxRect, the whole-lamp term's) meets k's, or it is image-wide /
// unknown (it may light any px). Lamps past kN5CmpMaxLamps have no rect: 1 (never happens on D - its list holds
// kN5DMaxLamps 255). Dropped with k (n5_list.h N5DOracleDamage c2_also), no B lamp is left to light k's rect.
inline std::vector<uint8_t> N5DC2Neighbours(const std::vector<N5StPair>& lamps, const N5View& v, uint32_t w, uint32_t h,
                                            uint32_t k) {
  std::vector<uint8_t> nb(lamps.size(), 0);
  if (k >= lamps.size() || k >= kN5CmpMaxLamps) return nb;
  for (size_t j = kN5CmpMaxLamps; j < lamps.size(); ++j) nb[j] = 1;
  const uint32_t n = uint32_t(std::min<size_t>(lamps.size(), kN5CmpMaxLamps));
  for (uint32_t eye = 0; eye < (v.right ? 2u : 1u); ++eye) {
    uint32_t klo = 0, khi = 0;
    N5StPairPxRect(lamps[k], v, eye, w, h, klo, khi);
    if (klo == kN5LampRectEmptyLo || N5LampRectIsImage(klo, khi, w, h)) continue;
    for (uint32_t j = 0; j < n; ++j) {
      if (j == k) continue;
      uint32_t lo = 0, hi = 0;
      N5StPairPxRect(lamps[j], v, eye, w, h, lo, hi);
      if (N5LampRectIsImage(lo, hi, w, h)) {
        nb[j] = 1;
        continue;
      }
      if (lo == kN5LampRectEmptyLo) continue;
      if ((lo & 0xFFFFu) <= (khi & 0xFFFFu) && (klo & 0xFFFFu) <= (hi & 0xFFFFu) && (lo >> 16) <= (khi >> 16) &&
          (klo >> 16) <= (hi >> 16))
        nb[j] = 1;
    }
  }
  return nb;
}
// c2's isolated lamps: in every eye the lamp's rect is all its own (its exclusive px are its whole rect, at least
// kN5DC2MinExcl of them - room for the whole-lamp term's evidence) and the eye holds no image-wide / unknown rect.
// Only the dropped lamp can light such a rect (every B lamp's light lies inside its own rect - N5WholeLampRects, the
// sampler's 0 px outside), so the compare's lamp words t4 / n5 there measure THAT lamp's whole light: the title's (t4:
// px more than 4 ULP above BEFORE) and N5's (n5: ALT != BEFORE). 1 = isolated.
inline std::vector<uint8_t> N5DIsolatedLamps(const N5DExclusiveEyes& e, uint64_t min_px) {
  const size_t n = e.eyes ? e.ex[0].size() : 0;
  std::vector<uint8_t> iso(n, e.eyes ? 1u : 0u);
  for (uint32_t eye = 0; eye < e.eyes; ++eye)
    for (size_t k = 0; k < n; ++k)
      if (e.unk[eye] || e.area[eye][k] < min_px || e.ex[eye][k] != e.area[eye][k]) iso[k] = 0;
  return iso;
}
// "s<enable><two-sided> f<func>/<ccw> p<pass>/<ccw> x<fail>/<ccw> z<zfail>/<ccw> r<ref> m<mask> w<wmask>
// d<enable><write><func> c<cull>" (Xenos enums: func 1 less .. 5 not equal, 6 gequal, 7 always; op 0 keep, 2 replace,
// 6 incr wrap, 7 decr wrap; ref / masks hex)
inline std::string N5StFixedText(const N5Fixed& f) {
  char b[128];
  std::snprintf(b, sizeof(b), "s%d%d f%u/%u p%u/%u x%u/%u z%u/%u r%02x m%02x w%02x d%d%d%u c%u",
                f.stencil_enable ? 1 : 0, f.two_sided ? 1 : 0, f.func, f.ccw_func, f.pass, f.ccw_pass, f.fail,
                f.ccw_fail, f.zfail, f.ccw_zfail, f.ref & 0xFFu, f.mask & 0xFFu, f.wmask & 0xFFu,
                f.depth_enable ? 1 : 0, f.depth_write ? 1 : 0, f.depth_func, f.cull);
  return b;
}
// The hit letters M / C / S: the mark's mesh / the contribution's / the support holds the px; lower case: known, does
// not; ?: unknown.
inline std::string N5StHitText(uint8_t h) {
  std::string t(3, '-');
  t[0] = (h & kStUnkMesh) ? '?' : (h & kStHitMark) ? 'M' : 'm';
  t[1] = (h & kStUnkMesh) ? '?' : (h & kStHitCon) ? 'C' : 'c';
  t[2] = (h & kStUnkSup) ? '?' : (h & kStHitSup) ? 'S' : 's';
  return t;
}
inline const char* N5FpName(uint8_t fp) {
  return fp == kN5FpKnown ? "known" : fp == kN5FpUnbounded ? "unbounded" : "unread";
}
// One pair of the "n5 l-stencil" lines: k=<pos> pair=<plan index> cmd=<mark>/<contribution> fam= vs=<mark>/<con>
// state= clip=<plan>/<head> cone= fp= hit=<MCS> m=[x0,y0,x1,y1] c=[...] s=[...] (px rects of the eye) mk=[...] co=[...]
inline std::string N5StPairText(const N5StPair& p, const N5View& v, uint32_t eye, int32_t x, int32_t y) {
  double r[3][4];
  const uint8_t ok = N5StPairRects(p, v, eye, r);
  const uint8_t h = N5StPairHitBox(p, v, eye, x, y, x, y);
  const auto rect = [&](uint32_t k) {
    if (!(ok & (1u << k))) return std::string("-");
    if (r[k][0] < -1e29) return std::string("full");
    char b[96];
    std::snprintf(b, sizeof(b), "%.0f,%.0f,%.0f,%.0f", std::floor(r[k][0]), std::floor(r[k][1]), std::ceil(r[k][2]),
                  std::ceil(r[k][3]));
    return std::string(b);
  };
  char head[224];
  std::snprintf(head, sizeof(head), "k=%u pair=%u cmd=%u/%u fam=%u vs=%u/%u state=%s clip=%s/%s cone=%d fp=%s hit=%s",
                p.pos, p.pair, p.mark, p.contrib, unsigned(p.family), unsigned(p.mark_vs), unsigned(p.contrib_vs),
                p.state < kStCount ? kStateNames[p.state] : "?", p.clip < kClipCount ? kClipNames[p.clip] : "?",
                !p.facts ? "-" : p.fclip < kClipCount ? kClipNames[p.fclip] : "?", p.cone ? 1 : 0,
                p.facts ? N5FpName(p.fp) : "nofacts", N5StHitText(h).c_str());
  return std::string(head) + " m=[" + rect(0) + "] c=[" + rect(1) + "] s=[" + rect(2) + "] mk=[" +
         (p.facts ? N5StFixedText(p.mk) : std::string("-")) + "] co=[" +
         (p.facts ? N5StFixedText(p.co) : std::string("-")) + "]";
}
// The recorder's plan-cost histogram: plan_us in 10 us bins (the last one open), p90 for the n5 line.
inline constexpr uint32_t kN5PlanHistBins = 64;
inline uint32_t N5PlanHistBin(uint64_t ns) { return uint32_t(std::min<uint64_t>(ns / 10000u, kN5PlanHistBins - 1)); }
inline double N5PlanHistP(const std::array<uint32_t, kN5PlanHistBins>& h, double q) {
  uint64_t total = 0;
  for (uint32_t v : h) total += v;
  if (!total) return 0.0;
  const double want = q * double(total);
  uint64_t acc = 0;
  for (uint32_t b = 0; b < kN5PlanHistBins; ++b) {
    acc += h[b];
    if (double(acc) >= want) return 10.0 * double(b + 1);  // (the bin's upper edge, us)
  }
  return 10.0 * kN5PlanHistBins;
}

// ---- constant-bank reads without materializing (the plan cost) ---------------------------------------------------
// Registers [begin, end) (bytes) of a constant-bank version as host floats, resolved word by word the way
// AuthoritativeConstantState::Materialize builds the bank, without building it: walking from the version to its parents,
// the first node that holds the word wins - its materialized bank (guest order; within materialized_bytes when set), its
// lean host copy (host order; within quest_lean_host_bytes), or the last of its delta ranges covering the word (guest
// order). A chain that ends without a materialized base reads 0 (Materialize starts from zeros). Returns the deepest
// source used (kN5BankMat / kN5BankHost / kN5BankDelta / kN5BankZero), or kN5BankFail (a word straddling a range, an
// out-of-range offset, a malformed range, a chain deeper than max_depth, a node of another byte_size, a partially
// materialized ancestor, a lean-host ancestor - the last three as Materialize, which fails / does not read them): the
// caller then materializes as before. Not mirrored: Materialize also fails a bank when ANY range of a chain node is
// malformed (ValidateConstantPayloadDelta), while this reader judges only the ranges covering the read words - Apply
// stores only validated ranges, so such a node does not occur (and the words read are still the right ones).
// `Node` has the ConstantStateVersion members materialized (shared_ptr<const std::vector<uint8_t>>), materialized_bytes,
// byte_size, quest_lean_host, quest_lean_host_bytes, delta.ranges (destination_offset, payload_offset, byte_count),
// delta.payload and parent (a shared_ptr).
enum N5BankSrc : uint8_t { kN5BankFail = 0, kN5BankMat, kN5BankHost, kN5BankDelta, kN5BankZero, kN5BankSrcCount };
inline uint32_t N5Bswap32(uint32_t v) {
  return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
template <typename Node>
inline uint8_t N5ReadBankWords(const Node* v, size_t begin, size_t end, float* out, uint32_t max_depth = 64) {
  if (!v || (begin & 3u) || (end & 3u) || end < begin) return kN5BankFail;
  // Materialize's rules on the chain, judged once for the whole bank as Materialize does (not per word): below a top
  // version that is neither materialized nor lean, every node up to the first materialized one has the top's
  // byte_size and no lean host copy (Materialize does not read an ancestor's: it applies its delta and goes on), and
  // that base, when there is one, is complete (a partial base: Materialize returns {}) - else fail
  if (!v->materialized && !v->quest_lean_host) {
    uint32_t depth = 0;
    for (const Node* n = v; n; n = n->parent.get()) {
      if (++depth > max_depth || n->byte_size != v->byte_size) return kN5BankFail;
      if (n->materialized) {
        if ((n->materialized_bytes && n->materialized_bytes != n->byte_size) || n->materialized->size() != v->byte_size)
          return kN5BankFail;
        break;
      }
      if (n != v && n->quest_lean_host) return kN5BankFail;
    }
  }
  uint8_t worst = kN5BankMat;
  for (size_t off = begin; off < end; off += 4) {
    const Node* n = v;
    uint32_t depth = 0;
    bool done = false;
    uint32_t word = 0;
    while (n) {
      if (++depth > max_depth || off + 4 > n->byte_size) return kN5BankFail;
      if (n->materialized) {
        if ((n->materialized_bytes && off + 4 > n->materialized_bytes) || off + 4 > n->materialized->size())
          return kN5BankFail;
        std::memcpy(&word, n->materialized->data() + off, 4);
        word = N5Bswap32(word);
        done = true;
        break;
      }
      if (n->quest_lean_host) {
        if (off + 4 > n->quest_lean_host_bytes) return kN5BankFail;
        std::memcpy(&word, n->quest_lean_host + off, 4);
        worst = std::max<uint8_t>(worst, kN5BankHost);
        done = true;
        break;
      }
      const auto& ranges = n->delta.ranges;
      for (size_t k = ranges.size(); k-- > 0;) {
        const auto& r = ranges[k];
        const size_t d0 = r.destination_offset, d1 = d0 + r.byte_count;
        if (off + 4 <= d0 || off >= d1) continue;
        if (off < d0 || off + 4 > d1 || d1 > n->byte_size ||
            size_t(r.payload_offset) + r.byte_count > n->delta.payload.size())
          return kN5BankFail;  // (a word straddling a range edge / a malformed range: let Materialize judge it)
        std::memcpy(&word, n->delta.payload.data() + r.payload_offset + (off - d0), 4);
        word = N5Bswap32(word);
        worst = std::max<uint8_t>(worst, kN5BankDelta);
        done = true;
        break;
      }
      if (done) break;
      n = n->parent.get();
    }
    if (!done) {
      word = 0;  // (no materialized base: Materialize starts from zeros)
      worst = std::max<uint8_t>(worst, kN5BankZero);
    }
    float f;
    std::memcpy(&f, &word, 4);
    out[(off - begin) / 4] = f;
  }
  return worst;
}
enum N5Why : uint8_t {
  kWhyFam = 0, kWhyVs6, kWhyCookie, kWhyClip, kWhyLatch, kWhyState, kWhyViews, kWhyStagemap, kWhyShared, kWhyC208,
  kWhyBankshort, kWhyG7, kWhyShort, kWhyGt128, kWhyTile32, kWhyUnpaired, kWhyCarrier, kWhyScope, kWhyDecode,
  kWhySegcap, kWhyFrame,
  kWhyRaster,  // record time: the contribution's raster state refuses against the carrier's (N5RasterDiff:
               // viewport rect, a user clip plane, sample mask, RGB writes; the scissor is carried per chunk) or
               // the mark's scissor / sample mask differ from its contribution's (N5PairRasterDiff)
  kWhyCount
};
inline constexpr const char* kWhyNames[kWhyCount] = {
    "fam", "vs6", "cookie", "clip", "latch", "state", "views", "stagemap", "shared", "c208", "bankshort",
    "g7", "short", "gt128", "tile32", "unpaired", "carrier", "scope", "decode", "segcap", "frame", "raster"};
// The VS kinds of the lamp draws (lamp_vs[vs1..vs6]); 0 = other.
inline uint8_t N5VsKind(uint64_t vs) {
  switch (vs) {
    case quest_nfg::kNfgVs1: return 1;
    case quest_nfg::kNfgVs2: return 2;
    case quest_nfg::kNfgVs3: return 3;
    case quest_nfg::kNfgVs4: return 4;
    case quest_nfg::kNfgVs5: return 5;
    case quest_nfg::kNfgVs6: return 6;
    default: return 0;
  }
}
struct N5Pair {
  uint32_t mark = 0, contrib = 0;          // command indices (N5Cmd::index; the positions in a full list)
  uint32_t mark_pos = 0, contrib_pos = 0;  // positions in the scanned list
  uint8_t family = 0xFF;  // quest_nd::NdFamily index (1 ps4 .. 5 ps14), 0xFF other (ps7 / ps10 / unknown)
  uint8_t mark_vs = 0, contrib_vs = 0;
  uint8_t state = kStOk, clip = kClipEqual;
  bool admitted = false;  // plan-time
  uint8_t why = kWhyCount;
};
struct N5Segment {
  uint32_t first = 0, count = 0;  // pairs [first, first + count)
  bool live = false;              // passed the plan-time caps
  uint32_t draws = 0;             // L draws it would take (<= max_lamps lamps each)
  uint8_t why = kWhyCount;
};
// gta4_quest_n5_segs -> the live segment cap: 1..kN5MaxChunks (0 reads as 1).
inline uint32_t N5SegCap(uint32_t cvar) { return std::clamp<uint32_t>(cvar, 1u, kN5MaxChunks); }
struct N5ScanIn {
  uint32_t families = 0x08u;  // gta4_quest_n5_families (1 << NdFamily)
  uint32_t min_lamps = 4;     // gta4_quest_n5_min
  uint32_t max_lamps = 128;   // gta4_quest_n5_max_lamps (per L draw)
  // live segments per frame, at most L's own chunk cap (kN5MaxChunks: the frame arena reserves that many lists).
  // The first build's 2 refused segcap:10233 pairs in session 0. Not a picture rule but not free
  // either: every L chunk re-records the carrier (a full-screen pass per eye), so the device takes the cap from
  // gta4_quest_n5_segs (default 2, N5SegCap) until a gpu_ms per chunk is measured; this pure default is the ceiling
  // (the host tests).
  uint32_t max_segs = kN5MaxChunks;
  bool frame_ok = true;       // no ceiling bit, not whole-eye refused, not an nd_census / stats / ov frame
  // the residue latch: true = spatial (a residue source latches only the later pairs whose footprint may overlap
  // its own; an unknown footprint on either side latches as before), false = the whole rest of the frame
  // (gta4_quest_n5_latch 0)
  bool spatial_latch = true;
  // gta4_quest_n5_clip_high: false = strict (a high_ok pair is refused, why clip, and is a residue source), true =
  // the rule (high_ok admitted, no source; N5ClipAdmitted / N5ClipResidue). The cvar's default is 1; this host struct
  // keeps false (the tests set it; the renderer passes the cvar)
  bool clip_high = false;
};
// A residue source of the frame: a residue-capable pair or an unpaired mark, with its footprint.
struct N5LatchSrc {
  bool known = false;
  float fp[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  uint64_t geom = 0;
};
struct N5Plan {
  size_t carrier = SIZE_MAX;   // the first sun-family vs0 draw
  uint32_t carriers = 0;       // sun-family vs0 draws in the frame
  bool carrier_ok = false;     // exactly one, before the first pair
  std::vector<N5Pair> pairs;
  std::vector<N5Segment> segs;
  uint32_t marks = 0, contribs = 0, unpaired_contrib = 0, unpaired_mark = 0;
  uint32_t lamp_vs[7] = {};    // lamp draws (marks + contributions) by VS kind (0 other)
  uint32_t other_family = 0;   // contributions whose PS is not ps4/5/6/9/14 (ps7 / ps10)
  std::vector<std::pair<uint64_t, uint32_t>> other_ps;  // ... by PS hash (<= 8)
  uint32_t state_bad = 0;      // pairs whose fixed state differs from R2 1.2 (incl. vs4 marks, alpha test / A2C)
  uint32_t inblock_other = 0;  // draws between the first and the last pair that are not lamp pairs
  std::vector<std::pair<uint64_t, uint32_t>> inblock_ps;  // ... by PS hash (<= 8)
  uint32_t runs = 0;           // maximal runs of adjacent pairs (whatever their admission): lamp_segs
  bool sun_adjacent = false;   // the first pair follows the carrier with no HDR writer between (FUSED's gate)
  bool gt128 = false;          // more than 128 pairs in the frame
  bool latched = false;        // a residue-capable pair / unpaired mark latched the rest of the frame
  uint32_t lamps_native = 0, lamps_title = 0;
  std::array<uint32_t, kWhyCount> why{};
  uint32_t xcheck_miss = 0;    // pairs outside NfgPlan's Light phase (census frames only)
  // the spatial latch: residue sources with a known / unknown footprint, pairs after a source that the frame-wide
  // latch would have refused but whose footprint is clear of every source (spared), the fam refusals by family
  // (ps4, ps5, ps6, ps9, other: what widening gta4_quest_n5_families would reach)
  uint32_t latch_src_known = 0, latch_src_unknown = 0, latch_spared = 0;
  std::array<uint32_t, 5> fam_split{};
  // high_ok pairs the strict rule made residue sources / refused with why clip (0 with clip_high)
  uint32_t clip_high_src = 0, clip_high_why = 0;
  // scratch (kept across frames by N5ScanInto: no allocation per frame once warm)
  std::vector<uint8_t> scratch;
  std::vector<N5LatchSrc> srcs;
  void Reset() {
    carrier = SIZE_MAX;
    carriers = 0;
    carrier_ok = false;
    pairs.clear();
    segs.clear();
    marks = contribs = unpaired_contrib = unpaired_mark = 0;
    for (uint32_t& v : lamp_vs) v = 0;
    other_family = 0;
    other_ps.clear();
    state_bad = inblock_other = 0;
    inblock_ps.clear();
    runs = 0;
    sun_adjacent = gt128 = latched = false;
    lamps_native = lamps_title = 0;
    why.fill(0);
    xcheck_miss = 0;
    latch_src_known = latch_src_unknown = latch_spared = 0;
    fam_split.fill(0);
    clip_high_src = clip_high_why = 0;
    srcs.clear();
  }
};
inline uint32_t N5FamSplitIndex(uint8_t family) {
  switch (family) {
    case 1: return 0;  // ps4
    case 2: return 1;  // ps5
    case 3: return 2;  // ps6
    case 4: return 3;  // ps9
    default: return 4;  // ps7 / ps10 / other
  }
}
inline void N5TallyHash(std::vector<std::pair<uint64_t, uint32_t>>& t, uint64_t h, size_t cap) {
  for (auto& e : t)
    if (e.first == h) {
      ++e.second;
      return;
    }
  if (t.size() < cap) t.emplace_back(h, 1u);
}
inline uint8_t N5FamilyOf(uint64_t ps) { return quest_nfg::NfgLightFamilyIndex(ps); }

// The scan into a kept plan (no allocation per frame once the vectors are warm). `c` is the full list (census, tests)
// or the compact one (N5CmdSink; the dry run / L): pairs, the carrier and the segments carry COMMAND indices.
inline void N5ScanInto(const std::vector<N5Cmd>& c, const N5ScanIn& in, N5Plan& p) {
  p.Reset();
  const size_t n = c.size();
  const auto idx = [&](size_t i) -> uint32_t { return c[i].index == kN5NoIndex ? uint32_t(i) : c[i].index; };
  // one pass: the carrier(s) (sun-family draws with vs0) and the pairs (a mark directly followed - phase markers
  // skipped - by a contribution of its occurrence); scratch[i]: 1 used by a pair, 2 an unpaired mark
  std::vector<uint8_t>& used = p.scratch;
  used.assign(n, 0);
  size_t carrier_pos = SIZE_MAX;
  for (size_t i = 0; i < n; ++i) {
    if (c[i].kind != N5Kind::kDraw) continue;
    if (N5SeftFamily(c[i].ps) && c[i].vs == kNdGmVs0) {
      if (carrier_pos == SIZE_MAX) carrier_pos = i;
      ++p.carriers;
    }
    const uint8_t vk = N5VsKind(c[i].vs);
    if (c[i].role == N5Role::kMark || c[i].role == N5Role::kContrib) ++p.lamp_vs[vk];
    if (c[i].role == N5Role::kMark) {
      ++p.marks;
      size_t j = i + 1;
      while (j < n && c[j].kind == N5Kind::kMarker) ++j;
      if (j < n && c[j].kind == N5Kind::kDraw && c[j].role == N5Role::kContrib && c[i].occ_next) {
        N5Pair pr;
        pr.mark = idx(i);
        pr.contrib = idx(j);
        pr.mark_pos = uint32_t(i);
        pr.contrib_pos = uint32_t(j);
        pr.family = N5FamilyOf(c[j].ps);
        pr.mark_vs = vk;
        pr.contrib_vs = N5VsKind(c[j].vs);
        pr.state = c[j].state;
        pr.clip = c[j].clip;
        p.pairs.push_back(pr);
        used[i] = used[j] = 1;
      } else {
        ++p.unpaired_mark;
        used[i] = 2;
      }
    } else if (c[i].role == N5Role::kContrib) {
      ++p.contribs;
      if (!used[i]) ++p.unpaired_contrib;
      if (N5FamilyOf(c[i].ps) == 0xFF) {
        ++p.other_family;
        N5TallyHash(p.other_ps, c[i].ps, 8);
      }
    }
  }
  if (carrier_pos != SIZE_MAX) p.carrier = idx(carrier_pos);
  p.gt128 = p.pairs.size() > 128;
  p.carrier_ok = p.carriers == 1 && (p.pairs.empty() || p.carrier < p.pairs.front().mark);
  // the residue latch follows command order: an unpaired mark or a residue-capable pair is a SOURCE; a later pair is
  // latched when some source's footprint may overlap its own (spatial_latch false or an unknown footprint on either
  // side: every later pair, as the first build did). Why the footprint is enough: a residue lives only in its source's
  // raster footprint, and a pair touches the stencil only in its own - disjoint footprints (same viewport) never read
  // or clear each other's residue, so skipping the later pair leaves the stencil and the light the title's.
  bool any_unknown = false;
  const auto add_src = [&](const N5Cmd& x) {
    N5LatchSrc s;
    s.known = in.spatial_latch && x.fp_ok;
    if (s.known) {
      std::memcpy(s.fp, x.fp, sizeof(s.fp));
      s.geom = x.geom;
      ++p.latch_src_known;
    } else {
      any_unknown = true;
      ++p.latch_src_unknown;
    }
    p.srcs.push_back(s);
    p.latched = true;
  };
  size_t um = 0;
  for (N5Pair& pr : p.pairs) {
    for (; um < pr.mark_pos; ++um)
      if (used[um] == 2) add_src(c[um]);
    if (pr.state != kStOk) ++p.state_bad;
    const N5Cmd& con = c[pr.contrib_pos];
    bool latch = false;
    if (!p.srcs.empty()) {
      latch = any_unknown || !in.spatial_latch || !con.fp_ok;
      for (size_t k = 0; !latch && k < p.srcs.size(); ++k)
        latch = p.srcs[k].geom != con.geom || N5FpOverlap(p.srcs[k].fp, con.fp);
    }
    uint8_t why = kWhyCount;
    if (!in.frame_ok) why = kWhyFrame;
    else if (!p.carrier_ok) why = kWhyCarrier;
    else if (latch) why = kWhyLatch;
    else if (pr.family == 5) why = kWhyCookie;
    else if (pr.mark_vs == 2 || pr.mark_vs == 5 || pr.contrib_vs == 6) why = kWhyVs6;
    else if (pr.family == 0xFF || !(in.families >> pr.family & 1u)) why = kWhyFam;
    else if ((pr.mark_vs != 1 && pr.mark_vs != 4) || pr.contrib_vs != 3 || pr.state != kStOk) why = kWhyState;
    else if (!N5ClipAdmitted(pr.clip, in.clip_high)) why = kWhyClip;
    if (!p.srcs.empty() && !latch && in.frame_ok && p.carrier_ok) ++p.latch_spared;
    if (why == kWhyFam) ++p.fam_split[N5FamSplitIndex(pr.family)];
    pr.admitted = why == kWhyCount;
    pr.why = why;
    // strict: a high_ok pair leaves the title's own 1 px residues (the clamp mismatch at the near plane) - it is
    // refused above and latches the later pairs whose footprint may overlap its own, as every other residue source
    if (!in.clip_high && pr.clip == kClipHighOk) {
      ++p.clip_high_src;
      if (why == kWhyClip) ++p.clip_high_why;
    }
    if (N5StateResidue(pr.state) || N5ClipResidue(pr.clip, in.clip_high)) add_src(con);
  }
  // runs / segments: consecutive pairs with only phase markers between (pair k's contribution, pair k+1's mark)
  const auto adjacent = [&](const N5Pair& a, const N5Pair& b) {
    for (size_t i = size_t(a.contrib_pos) + 1; i < b.mark_pos; ++i)
      if (c[i].kind != N5Kind::kMarker) return false;
    return true;
  };
  for (size_t k = 0; k < p.pairs.size(); ++k)
    if (k == 0 || !adjacent(p.pairs[k - 1], p.pairs[k])) ++p.runs;
  for (size_t k = 0; k < p.pairs.size();) {
    if (!p.pairs[k].admitted) {
      ++k;
      continue;
    }
    size_t e = k + 1;
    while (e < p.pairs.size() && p.pairs[e].admitted && adjacent(p.pairs[e - 1], p.pairs[e])) ++e;
    N5Segment s;
    s.first = uint32_t(k);
    s.count = uint32_t(e - k);
    p.segs.push_back(s);
    k = e;
  }
  uint32_t live = 0;
  for (N5Segment& s : p.segs) {
    uint8_t why = kWhyCount;
    if (s.count < in.min_lamps) why = kWhyShort;
    else if (live >= in.max_segs) why = kWhySegcap;
    s.live = why == kWhyCount;
    s.why = why;
    if (s.live) {
      ++live;
      const uint32_t cap = std::max(1u, in.max_lamps);
      s.draws = (s.count + cap - 1) / cap;
      if (s.count > 128) ++p.why[kWhyGt128];  // (split into <= 128 per draw: counted, not refused)
      p.lamps_native += s.count;
    } else {
      for (uint32_t k = 0; k < s.count; ++k) {
        p.pairs[s.first + k].admitted = false;
        p.pairs[s.first + k].why = why;
      }
    }
  }
  for (const N5Pair& pr : p.pairs)
    if (!pr.admitted && pr.why < kWhyCount) ++p.why[pr.why];
  p.why[kWhyUnpaired] += p.unpaired_contrib;
  p.lamps_title = uint32_t(p.pairs.size()) - p.lamps_native + p.unpaired_contrib;
  // in-block others and the adjacency of the first pair to the carrier
  if (!p.pairs.empty()) {
    for (size_t i = p.pairs.front().mark_pos; i <= p.pairs.back().contrib_pos && i < n; ++i) {
      if (c[i].sep) {
        p.inblock_other += c[i].draws;  // (a folded run: counted, its PS hashes not tallied)
      } else if (c[i].kind == N5Kind::kDraw && used[i] != 1) {
        ++p.inblock_other;
        N5TallyHash(p.inblock_ps, c[i].ps, 8);
      }
    }
    if (carrier_pos != SIZE_MAX && p.carrier < p.pairs.front().mark) {
      bool clean = true;
      for (size_t i = carrier_pos + 1; i < p.pairs.front().mark_pos; ++i)
        if ((c[i].kind == N5Kind::kDraw || c[i].sep) && c[i].writes_hdr) clean = false;
      p.sun_adjacent = clean;
    }
  }
}
inline N5Plan N5Scan(const std::vector<N5Cmd>& c, const N5ScanIn& in) {
  N5Plan p;
  N5ScanInto(c, in, p);
  return p;
}

// ---- record-time admission ("Admitted at record time"): a pure judge of the facts the renderer sources -------
// The family stage map: the stages a family reads -> the carrier ps0's stages (alb 0, RT1 1, RT2 2, depth 4, 806 5).
// ps4 / ps5 / ps6 read alb 0, RT1 1, RT2 2, depth 4, 806 5 (ps4: no 806); ps9 reads alb 0, RT1 1, depth 2, 806 4
// (nd_light.glsl ndLocalPrefix depth_stage); ps14 (cookie at 0) is never in L. -1: not read.
struct N5StageMap {
  int8_t carrier_stage[6] = {-1, -1, -1, -1, -1, -1};  // index: family stage 0..5
};
inline N5StageMap N5StageMapOf(uint8_t family) {
  N5StageMap m;
  switch (family) {
    case 1:  // ps4
      m.carrier_stage[0] = 0; m.carrier_stage[1] = 1; m.carrier_stage[2] = 2; m.carrier_stage[4] = 4;
      break;
    case 2:  // ps5
    case 3:  // ps6
      m.carrier_stage[0] = 0; m.carrier_stage[1] = 1; m.carrier_stage[2] = 2; m.carrier_stage[4] = 4;
      m.carrier_stage[5] = 5;
      break;
    case 4:  // ps9: depth at its stage 2, 806 at its stage 4
      m.carrier_stage[0] = 0; m.carrier_stage[1] = 1; m.carrier_stage[2] = 4; m.carrier_stage[4] = 5;
      break;
    default:
      break;
  }
  return m;
}
// The stages a family samples (nd_light_families.h NdFamilyTextureMask, restricted to 0..5).
inline uint32_t N5FamilyStages(uint8_t family) {
  switch (family) {
    case 1: return 0x17u;  // 0 1 2 4
    case 2:
    case 3: return 0x37u;  // 0 1 2 4 5
    case 4: return 0x17u;  // 0 1 2 4 (ps9: alb, RT1, depth, 806)
    case 5: return 0x37u;  // ps14: 0 cookie, 1 alb, 2 RT1, 4 RT2, 5 depth (never mapped)
    default: return 0u;
  }
}
// Every stage the family reads is mapped (the stagemap refusal otherwise).
inline bool N5StageMapComplete(uint8_t family) {
  const N5StageMap m = N5StageMapOf(family);
  const uint32_t st = N5FamilyStages(family);
  if (!st) return false;
  for (uint32_t s = 0; s < 6; ++s)
    if ((st >> s & 1u) && m.carrier_stage[s] < 0) return false;
  return true;
}
// G7: the hull P = c209 + s u (s = 0.662 c212.x c213.x from the MARK's VS) contains the RGB support of the
// contribution, the sphere of radius r_eff = sqrt(k / c[b+5].x) (b = 208: c213 of the CONTRIBUTION's VS; k = n5_list.h
// N5SupportK: 1 - 0.1^0.25 for ps4 / ps5 / ps6 / ps14, 1 - 3^-0.5 for ps9), when s * insphere(u) >= r_eff. k is
// N5SupportK exactly (was 0.4377 / 0.4226: the ps9 literal was 1.2e-4 below the support's k); s_con >= 0: the
// contribution's own scale (vs3: 0.662 c212.x c214.x) - the ratio uses min(s_mark, s_con) (the title lights only where
// BOTH the mark's and the contribution's mesh cover).
inline double N5ReffK(uint8_t family) { return N5SupportK(family); }
// The earlier ratio, bit for bit (k = the old literals 0.4377 / 0.4226, the mark's scale only): the control's
// (gta4_quest_n5_g7 0) admission and the bits line's g7= block in both modes (so g7= stays comparable to the logs; the
// enforced ratio is in g7h= / g7x= only).
inline double N5G7RatioPre(float c212x, float c213x_mark, float cb5x_contrib, uint8_t family) {
  const double s = std::fabs(0.662 * double(c212x) * double(c213x_mark));
  if (!(cb5x_contrib > 0.0f) || !std::isfinite(cb5x_contrib) || !std::isfinite(s)) return -1.0;
  const double r = std::sqrt((family == 4 ? 0.4226 : 0.4377) / double(cb5x_contrib));
  return r > 0.0 ? s / r : -1.0;
}
inline double N5G7S(float c212x, float c213x) { return std::fabs(0.662 * double(c212x) * double(c213x)); }
inline double N5G7Ratio(float c212x, float c213x_mark, float cb5x_contrib, uint8_t family, double s_con = -1.0) {
  double s = N5G7S(c212x, c213x_mark);
  if (s_con >= 0.0) s = std::min(s, s_con);
  if (!(cb5x_contrib > 0.0f) || !std::isfinite(cb5x_contrib) || !std::isfinite(s)) return -1.0;
  const double r = std::sqrt(N5ReffK(family) / double(cb5x_contrib));
  return r > 0.0 ? s / r : -1.0;
}
// The G7 rule enforced (gta4_quest_n5_g7 1; opt-in - the default is 0:
// under the tolerance the G7 shell is far below the budget; G7 stays as built): a pair is admitted only when its MARK's
// hull and its contribution's, both sourced on the device from the drawn mesh (quest/deferred/nd_la_clip.h NdLaHullBE),
// contain the support sphere with a margin: ratio x insphere >= kN5G7Admit. Refused (kWhyG7) by the first reason
// (N5G7Why, the bits line's g7x=): the registers unread (ratio < 0), a cone mark (c208.x 2 / 4: no G7 formula for the
// cone paths yet), the mark's c209.xyz / c208.x not bit-equal to the contribution's (the support's centre is the
// contribution's
// c209: meshes about another centre are not modelled), a hull not sourced (unverified: open, a primitive type the
// check does not model, ...), the ratio. gta4_quest_n5_g7 0 (the default) = the earlier rule bit for bit:
// insphere = gta4_quest_n5_insphere (default 0 = unsourced: admitted and counted); the g7x= counters still say what
// the enforced rule would refuse.
inline constexpr double kN5G7Admit = 1.0 + 1e-4;
// The fp32 position error of the title's hull: its vertices are P = c209 + s u in floats (and then world -> clip), so
// the hull's faces sit up to ~1 ULP of (|c209| + s) off the exact c209 + s u - an ABSOLUTE error (6e-5 m at |c209| ~
// 1000, 1.2e-4 m at ~ 2000) that the relative margins above (kN5G7Admit, kNdLaHullShrink) do not cover for small
// lamps. The enforced rule takes it off the hull in metres, as NdLaClipOfVs1 does for the same P (nd_la_clip.h: 1e-5
// (|c209| + s) + 1 mm, ~80 x the rounding bound): admitted iff s * insphere - (kN5G7PosRel (|c209| + s) +
// kN5G7PosAbs) >= kN5G7Admit * r_eff, i.e. ratio x insphere_eff >= kN5G7Admit with insphere_eff = insphere -
// (kN5G7PosRel (|c209| + s) + kN5G7PosAbs) / s (N5G7Facts::insphere; <= 0 refuses as kG7Ratio).
inline constexpr double kN5G7PosRel = 1e-5, kN5G7PosAbs = 1e-3;
enum N5G7Why : uint8_t { kG7Ok = 0, kG7Unread, kG7Cone, kG7Reg, kG7Hull, kG7Ratio, kG7WhyCount };
inline constexpr const char* kG7WhyNames[kG7WhyCount] = {"ok", "unread", "cone", "reg", "hull", "ratio"};
// The ratio histogram of the bits line's g7h= (point pairs): < 1.04, [1.04, 1.05), [1.05, 1.06), [1.06, 1.07), >= 1.07
// (the frequency-4 octahedron's bound is 1 / 0.942809 = 1.0607).
inline constexpr uint32_t kN5G7HistBins = 5;
inline uint32_t N5G7HistBin(double ratio) {
  return ratio < 1.04 ? 0u : ratio < 1.05 ? 1u : ratio < 1.06 ? 2u : ratio < 1.07 ? 3u : 4u;
}
struct N5G7Facts {
  double ratio = -1.0;  // s / r_eff with s = min(s_mark, s_con) (< 0: unreadable)
  double s_mark = 0.0, s_con = 0.0;
  bool cone = false;        // the mark's c208.x is 2 or 4
  bool reg_equal = false;   // the mark's c209.xyz and c208.x bit-equal to the contribution's
  double insphere = -1.0;   // the enforced rule's insphere: min(hull_mark, hull_con[, cvar > 0]) less the fp32
                            // position margin (kN5G7PosRel / kN5G7PosAbs, in unit-mesh units); -1: not usable
  double hull_ins = 0.0;    // min(hull_mark, hull_con[, cvar > 0]) itself (> 0 once the hulls are usable; stats)
  uint8_t would = kG7Unread;  // what the enforced rule decides (kG7Ok: admitted)
};
// m208: the MARK's VS c208..c215 (vs1: c212.x, c213.x the scale), c208: the CONTRIBUTION's VS c208..c216 (vs3: c212.x,
// c214.x its scale, c213.x the support's 1 / r^2), hull_mark / hull_con: the sourced insphere of each draw's unit hull
// (> 0; 0 = not sourced), cvar_insphere: gta4_quest_n5_insphere (> 0 only lowers the value).
inline N5G7Facts N5G7FactsOf(const float m208[32], const float c208[36], uint8_t family, double hull_mark,
                             double hull_con, double cvar_insphere) {
  N5G7Facts g;
  g.s_mark = N5G7S(m208[16], m208[20]);
  g.s_con = N5G7S(c208[16], c208[24]);
  g.ratio = N5G7Ratio(m208[16], m208[20], c208[20], family, std::isfinite(g.s_con) ? g.s_con : -1.0);
  g.cone = m208[0] == 2.0f || m208[0] == 4.0f;
  g.reg_equal = std::memcmp(&m208[0], &c208[0], 4) == 0 && std::memcmp(&m208[4], &c208[4], 12) == 0;
  double ins = std::min(hull_mark, hull_con);
  if (cvar_insphere > 0.0) ins = std::min(ins, cvar_insphere);
  if (g.ratio < 0.0 || !std::isfinite(g.s_con)) {
    g.would = kG7Unread;
  } else if (g.cone) {
    g.would = kG7Cone;
  } else if (!g.reg_equal) {
    g.would = kG7Reg;
  } else if (!(hull_mark > 0.0) || !(hull_con > 0.0)) {
    g.would = kG7Hull;
  } else {
    const double s = std::min(g.s_mark, g.s_con);
    const double cn = std::sqrt(double(c208[4]) * c208[4] + double(c208[5]) * c208[5] + double(c208[6]) * c208[6]);
    g.hull_ins = ins;
    g.insphere = s > 0.0 && std::isfinite(cn) ? ins - (kN5G7PosRel * (cn + s) + kN5G7PosAbs) / s : -1.0;
    g.would = g.insphere > 0.0 && g.ratio * g.insphere >= kN5G7Admit ? kG7Ok : kG7Ratio;
  }
  return g;
}
// The G7 facts of one chunk lamp at the px (x, y) of `eye` at depth `depth` (NaN: none), appended to its "n5 l-cover
// lamp" line: "mtype= regeq= g7r= sm= sc= hm= hc= g7w= q= hr=" - the mark's c208.x, the mark's c209.xyz / c208.x
// bit-equal to the contribution's, the ratio s / r_eff (s = min(sm, sc)), the mark's / contribution's scale, the
// sourced insphere of each hull (0: not sourced), what the enforced rule decides (kG7WhyNames), and q = |P -
// c209_mark| / s_mark of the scene point under the px against hr = the mark hull's radius along (P - c209_mark) (unit
// mesh units; -1: no hull / no depth). An extra px of the G7 shell has rho < 1 (in the support) and q > hr (outside
// the mark's hull). Then "qc= hrc=": the same against the CONTRIBUTION's draw (its c209, s_con, its hull) - the title
// lights only inside both, so a shell px outside the contribution's hull alone shows qc > hrc.
inline std::string N5G7LampText(const N5StPair& d, const N5View& v, uint32_t eye, int32_t x, int32_t y,
                                double depth) {
  if (!d.src_ok || !d.mark_ok) return "g7=-";
  const N5G7Facts g = N5G7FactsOf(&d.mark_regs[0][0], &d.src.vs[0][0], d.family, d.hull_mark, d.hull_con, 0.0);
  double q = -1.0, hr = -1.0, qc = -1.0, hrc = -1.0;
  double P[3], wp = 0.0;
  if (std::isfinite(depth) && x >= 0 && N5UnprojectPx(d.src.mark_vp, v, eye, x, y, depth, P, &wp)) {
    const auto along = [&P](const float* c209, double s, const quest_ndla::NdLaHull* h, double& qo, double& ho) {
      const double dir[3] = {P[0] - double(c209[0]), P[1] - double(c209[1]), P[2] - double(c209[2])};
      const double len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
      if (s > 0.0) qo = len / s;
      if (h) ho = quest_ndla::NdLaHullRadiusAlong(*h, dir);
    };
    along(d.mark_regs[1], g.s_mark, d.hull.get(), q, hr);
    along(d.src.vs[1], g.s_con, d.hull_c.get(), qc, hrc);
  }
  char buf[320];
  std::snprintf(buf, sizeof(buf),
                "mtype=%g regeq=%d g7r=%.4f sm=%.5g sc=%.5g hm=%.6f hc=%.6f g7w=%s q=%.4f hr=%.4f qc=%.4f hrc=%.4f",
                double(d.mark_regs[0][0]), g.reg_equal ? 1 : 0, g.ratio, g.s_mark, g.s_con, d.hull_mark, d.hull_con,
                kG7WhyNames[g.would < kG7WhyCount ? g.would : 0], q, hr, qc, hrc);
  return buf;
}
struct N5RecIn {
  bool views_equal = true;      // every mapped stage's view equals the carrier's
  bool samplers_equal = true;   // ... and its sampler
  bool stagemap_ok = true;      // N5StageMapComplete
  bool frame_consts_equal = true;  // PS c12 / c15 / c208 / c209 equal across the segment (c208)
  bool bankshort = false;       // a needed register range is short (range_short)
  double g7_ratio = -1.0;       // N5G7Ratio (< 0: unreadable)
  // g7_enforce false (the earlier rule, gta4_quest_n5_g7 0): 0 = unsourced (G7 counted, not refused), > 0 the cvar's
  // insphere. g7_enforce true: N5G7Facts::insphere - > 0 the sourced hulls', <= 0 (unverified, a cone, a mark /
  // contribution register mismatch, unsourced) refuses.
  double insphere = 0.0;
  bool g7_enforce = true;       // gta4_quest_n5_g7 (the renderer passes the cvar: default 0; this host struct
                                // keeps true - the tests set it)
  bool raster_equal = true;     // scissor and user clip planes as the carrier's
};
// The raster state of a contribution against its carrier's, AS THE RECORDER APPLIES IT (BindCommonDrawState): the
// window scissor rect (PA_SC_WINDOW_SCISSOR, the XDK's intersection of the D3D scissor and the viewport) is applied
// WHATEVER scissor_enable says (the enable is not read by the recorder - the old rule compared the rects only with
// the enable on, and missed rects that differ with it off); the viewport rect maps vs0's NDC (its ray) and the lamp
// volumes to the same pixels and bounds the rasterised area; a user clip plane is applied to the CLIP-SPACE position,
// i.e. to vs0's (x, y, 0, 1) for the N5 draw and to the hull's far faces for the title, so it is equal only when it
// is off on both (a plane with a z term clips other pixels; with z = 0 the sign is equal up to interpolation rounding
// on the boundary line - not provably equal, so refused); the sample mask; the contribution's RT0 RGB write bits (the
// N5 draw writes RGB).
// The scissor is NOT a refusal: the N5 draw of a chunk carries the chunk's own rect (n5_l.inc: BindCommonDrawState's
// scissor for the re-recorded carrier, N5ScissorOf), and chunks split where the rect changes (n5_list.h
// N5SplitSegmentKeyed) - exact: the scissor is a per-pixel test on the same framebuffer coordinates.
struct N5Raster {
  int32_t scissor[4] = {};      // the window scissor rect (logical px, raw; the recorder clamps it to the target)
  uint32_t scissor_enable = 0;  // (diagnostic only: the recorder does not read it)
  uint32_t viewport[6] = {};    // viewport x, y, width, height, min depth, max depth (raw float bits)
  uint32_t neg11 = 0;           // the clip space convention (-1..1 z)
  uint32_t ucp_mask = 0;        // user clip plane enable bits (clip control & 0x3F)
  uint32_t ucp[4] = {};         // plane 0 (the only one the renderer supports)
  uint32_t sample_mask = 0xFFFFu;
  uint32_t color_write = 0xFu;  // RT0's write bits (R G B A = 1 2 4 8)
};
enum N5RasterField : uint8_t {
  kRasterOk = 0,
  kRasterViewport,     // the viewport rect (x, y, w, h) differs from the carrier's
  kRasterUcpCarrier,   // the carrier draws with a user clip plane (it would clip the N5 draw by vs0's z = 0 position)
  kRasterUcp,          // the contribution draws with a user clip plane
  kRasterSampleMask,   // the sample mask differs
  kRasterRgb,          // the contribution does not write all of RT0's RGB
  kRasterMarkSc,       // the MARK's window scissor differs from its contribution's
  kRasterMarkSmask,    // the mark's sample mask differs from its contribution's
  kRasterCount
};
inline constexpr const char* kRasterNames[kRasterCount] = {"ok",  "viewport", "ucp_carrier", "ucp",
                                                           "smask", "rgb",    "mark_sc",     "mark_smask"};
inline constexpr uint32_t kN5UcpEnableMask = 0x3Fu;
// The first field that refuses (kRasterOk: the N5 draw of the carrier, with the chunk's scissor, rasterises the pixels
// the contribution may write).
inline uint8_t N5RasterDiff(const N5Raster& c, const N5Raster& k) {
  for (int i = 0; i < 4; ++i)
    if (c.viewport[i] != k.viewport[i]) return kRasterViewport;
  if (k.ucp_mask & kN5UcpEnableMask) return kRasterUcpCarrier;
  if (c.ucp_mask & kN5UcpEnableMask) return kRasterUcp;
  if ((c.sample_mask & 0xFFFFu) != (k.sample_mask & 0xFFFFu)) return kRasterSampleMask;
  if ((c.color_write & 0x7u) != 0x7u) return kRasterRgb;
  return kRasterOk;
}
inline bool N5RasterEqual(const N5Raster& c, const N5Raster& k) { return N5RasterDiff(c, k) == kRasterOk; }
// The scissor the recorder applies (BindCommonDrawState: the raw rect clamped to the logical target, left <= right,
// top <= bottom), for the split key and the override.
inline void N5ScissorClamp(const int32_t raw[4], uint32_t logical_w, uint32_t logical_h, int32_t out[4]) {
  const int32_t lw = int32_t(logical_w), lh = int32_t(logical_h);
  out[0] = std::clamp(raw[0], int32_t(0), lw);
  out[1] = std::clamp(raw[1], int32_t(0), lh);
  out[2] = std::clamp(raw[2], out[0], lw);
  out[3] = std::clamp(raw[3], out[1], lh);
}
// The split key of a contribution's scissor: the raw rect packed EXACTLY (no hash: a collision would put two rects
// into one chunk). Each coordinate is clamped to [-32768, 32767] (the decode gives -16384..32766: 14-bit fields plus a
// 15-bit signed window offset) - values beyond it clamp to the same edge of any target the recorder can bind, so equal
// keys mean an equal applied scissor. Two rects equal after the recorder's clamp but not raw split a chunk -
// conservative, never wrong.
inline uint64_t N5ScissorKey(const int32_t s[4]) {
  uint64_t key = 0;
  for (int i = 0; i < 4; ++i)
    key = key << 16 | uint64_t(uint16_t(std::clamp(s[i], int32_t(-32768), int32_t(32767)) + 32768));
  return key;
}
// The pair's raster state: the contribution against the carrier (N5RasterDiff), then the MARK against its
// contribution. The title lights a lamp's pixel only where the mark counted the stencil (the mark draws z-fail incr /
// decr from 0xFF; the contribution tests NOTEQUAL 0xFF and REPLACEs it back): a mark scissored or sample-masked
// narrower than its contribution leaves pixels the title never lights but N5 would (N5 shades the analytic support
// inside the chunk's = the contribution's scissor); a wider one leaves a stencil residue outside the contribution's
// rect that later title pairs see and the skipped chunk would not leave. Equal key (the exact raw rect) and equal
// sample mask make the mark's and the contribution's rasterised areas equal (the viewport, the clip convention and the
// user clip plane enables are already equal across the pair: N5PairState's geom, kStGeom; the contribution has no
// plane by N5RasterDiff).
inline uint8_t N5PairRasterDiff(const N5Raster& mark, const N5Raster& c, const N5Raster& k) {
  const uint8_t f = N5RasterDiff(c, k);
  if (f != kRasterOk) return f;
  if (N5ScissorKey(mark.scissor) != N5ScissorKey(c.scissor)) return kRasterMarkSc;
  if ((mark.sample_mask & 0xFFFFu) != (c.sample_mask & 0xFFFFu)) return kRasterMarkSmask;
  return kRasterOk;
}
// The carrier's viewport maps vs0's clip z = 0 (w = 1) to framebuffer depth 0 (the reversed-Z sky value): Vulkan depth
// = minDepth + z (maxDepth - minDepth) with the 0..1 clip convention (SelectNativeViewport clamps both to [0, 1]); with
// -1..1 (negativeOneToOne) z = 0 lands on (min + max) / 2. Then the N5 pipeline's depth test LESS against d810 culls
// exactly the sky. Otherwise the N5 draw runs with the depth test OFF (n5_lamps.frag's own depth == 0 exit culls the
// same pixels: the test was an optimisation, never part of the support) - no refusal.
// The N5 pipeline's depth test is OFF, whatever the mapping: the LESS test was an optimisation only, and its exactness
// rested on the model above (fragment depth of vs0's z = 0 == minDepth), never checked on the device (no N5 pipeline
// was ever built there; a VS translator z offset would cull lamps at 0 < Z <= d0). The module's depth == 0 exit is the
// whole sky cull; N5CarrierZeroDepth stays a diagnostic (l-carrier, l[...depth_range=]). One pipeline variant (no
// per-frame flip, no second synchronous compile).
inline constexpr bool kN5LDepthTest = false;
inline bool N5CarrierZeroDepth(uint32_t min_bits, uint32_t max_bits, bool neg11) {
  float mn, mx;
  std::memcpy(&mn, &min_bits, 4);
  std::memcpy(&mx, &max_bits, 4);
  if (!std::isfinite(mn) || !std::isfinite(mx)) return false;
  mn = std::clamp(mn, 0.0f, 1.0f);
  mx = std::clamp(mx, 0.0f, 1.0f);
  return neg11 ? (mn == 0.0f && mx == 0.0f) : mn == 0.0f;
}
// kWhyCount: admitted at record time; else the reason. `g7_unsourced` counts G7 misses while the insphere is unknown
// (the earlier rule only: with g7_enforce an unsourced insphere refuses and is never counted there).
inline uint8_t N5RecordAdmit(const N5RecIn& r, bool* g7_unsourced = nullptr) {
  if (!r.stagemap_ok) return kWhyStagemap;
  if (!r.views_equal || !r.samplers_equal) return kWhyViews;
  if (r.bankshort) return kWhyBankshort;
  if (!r.frame_consts_equal) return kWhyC208;
  if (!r.raster_equal) return kWhyRaster;
  if (r.g7_ratio < 0.0) return kWhyG7;
  if (r.g7_enforce) return r.insphere > 0.0 && r.g7_ratio * r.insphere >= kN5G7Admit ? kWhyCount : kWhyG7;
  if (r.insphere <= 0.0) {
    if (g7_unsourced) *g7_unsourced = true;
    return kWhyCount;
  }
  return r.g7_ratio * r.insphere >= 1.0 ? kWhyCount : kWhyG7;
}
// The frame's record-time admission + split, ONE function for N5WalkEnd and the host tests. `verdict(seg, k)` gives
// pair seg.first + k's record-time verdict (the renderer: from the frame's commands - N5RecordAdmit with
// N5PairRasterDiff; called in pair order, k == 0 first in every live segment, only while the carrier exists). Every
// pair of a live segment ends in exactly one of: a chunk (native), why[carrier] (no carrier command), why[frame] (a
// null mark / contribution), the record-time why (raster[] by field for kWhyRaster), why[short] (admitted, left in a
// run < min after the split). The split: runs of admitted pairs with one key (the contribution's N5ScissorKey), >= min,
// <= max per draw. split_sc: admitted neighbours split by a key change (the scissor's share of short runs / extra
// draws); first_sc: the first such pair (absolute index), for the one-shot line. The plan-time why[] is NOT added here.
struct N5PairVerdict {
  bool cmds = true;            // the pair's mark and contribution are in the frame's command list
  uint8_t why = kWhyCount;     // N5RecordAdmit: kWhyCount = admitted
  uint8_t raster = kRasterOk;  // why == kWhyRaster: N5PairRasterDiff's field
  uint64_t key = 0;            // the split key: N5ScissorKey(the contribution's window scissor)
};
struct N5RecTally {
  std::array<uint64_t, kWhyCount> why{};
  std::array<uint64_t, kRasterCount> raster{};
  uint64_t rec_checked = 0, split_sc = 0, native = 0;
  uint32_t live = 0, draws = 0;
  uint32_t first_sc = UINT32_MAX;
};
struct N5SplitScratch {  // (kept by the caller: no allocation per segment)
  std::vector<uint8_t> adm, in_chunk;
  std::vector<uint64_t> keys;
  std::vector<N5Chunk> seg_chunks;
};
template <typename VerdictFn>
inline void N5AdmitFrame(N5Plan& p, bool carrier, VerdictFn&& verdict, uint32_t min_lamps, uint32_t max_lamps,
                         N5RecTally& t, std::vector<N5Chunk>& chunks, N5SplitScratch& sc) {
  chunks.clear();
  for (N5Segment& seg : p.segs) {
    if (!seg.live) continue;
    sc.keys.assign(seg.count, 0);
    for (uint32_t k = 0; k < seg.count; ++k) {
      N5Pair& pr = p.pairs[seg.first + k];
      uint8_t why;
      if (!carrier) {
        why = kWhyCarrier;
      } else {
        const N5PairVerdict v = verdict(static_cast<const N5Segment&>(seg), k);
        if (!v.cmds) {
          why = kWhyFrame;
        } else {
          ++t.rec_checked;
          sc.keys[k] = v.key;
          why = v.why;
          if (why == kWhyRaster) ++t.raster[v.raster < kRasterCount ? v.raster : 0];
        }
      }
      if (why < kWhyCount) {
        ++t.why[why];
        pr.admitted = false;
        pr.why = why;
      }
    }
    sc.adm.assign(seg.count, 0);
    for (uint32_t k = 0; k < seg.count; ++k) {
      sc.adm[k] = p.pairs[seg.first + k].admitted ? 1u : 0u;
      if (k && sc.adm[k] && sc.adm[k - 1] && sc.keys[k] != sc.keys[k - 1]) {
        ++t.split_sc;
        if (t.first_sc == UINT32_MAX) t.first_sc = seg.first + k;
      }
    }
    N5SplitSegmentKeyedInto(sc.adm, sc.keys, min_lamps, max_lamps, sc.seg_chunks);
    sc.in_chunk.assign(seg.count, 0);
    for (const N5Chunk& ch : sc.seg_chunks) {
      for (uint32_t k = ch.first; k < ch.first + ch.count; ++k) sc.in_chunk[k] = 1;
      chunks.push_back({seg.first + ch.first, ch.count});
      t.native += ch.count;
    }
    for (uint32_t k = 0; k < seg.count; ++k) {
      if (!sc.adm[k] || sc.in_chunk[k]) continue;
      N5Pair& pr = p.pairs[seg.first + k];
      pr.admitted = false;
      pr.why = kWhyShort;
      ++t.why[kWhyShort];
    }
    seg.live = !sc.seg_chunks.empty();
    seg.draws = uint32_t(sc.seg_chunks.size());
    if (seg.live) {
      ++t.live;
      t.draws += seg.draws;
    }
  }
}

// ---- R2: the 813.a chain after the lamp block (`a813=`) ------------------------------
// The first command after the lamp block that writes the HDR target's alpha whole (`kill`: alpha written, no blend) or
// reads it: a blend factor reading the destination alpha on a draw into the HDR target (`dst`; the HUD's DST_ALPHA
// chain), a blended alpha write (`rmw`), or a draw sampling an 813 resolve - 823 (S2a: the fog folds 813 through the
// 823 swap with nd_fog 13, so the fog's 823 read is the fold's read), the composite's 823 (T1), 849 (T2) (`s823` /
// `s849`: candidates - whether that PS reads .a is quest/tools/nd/hdra_readers.py's call, by hash). `none` = no
// event in the frame (the chain ends at the present: the alpha never reaches a reader in the records).
enum N5A813 : uint8_t { kA813None = 0, kA813Kill, kA813Dst, kA813Rmw, kA813S823, kA813S849, kA813NoLamps, kA813Count };
inline constexpr const char* kA813Names[kA813Count] = {"none", "kill", "dst", "rmw", "s823", "s849", "nolamps"};
inline bool N5BlendReadsDstAlpha(uint32_t b) {
  const auto rd = [](uint32_t f) { return f == 10u || f == 11u || f == 16u; };  // DestAlpha, 1-DestAlpha, SrcAlphaSat
  return rd(b & 0x1Fu) || rd(b >> 8 & 0x1Fu) || rd(b >> 16 & 0x1Fu) || rd(b >> 24 & 0x1Fu);
}
struct N5A813Event {
  uint8_t kind = kA813None;
  uint32_t index = 0;
  uint8_t phase = quest_nfg::kPhUnknown;
  uint64_t ps = 0;
};
template <typename Access>
N5A813Event N5A813Chain(const Access& a, const quest_nfg::NfgFramePlan& p, size_t after) {
  N5A813Event e;
  if (after == SIZE_MAX) {
    e.kind = kA813NoLamps;
    return e;
  }
  const NdGmRoles& r = p.roles;
  const size_t n = a.size();
  for (size_t i = after + 1; i < n; ++i) {
    const quest_nfg::NfgCmd& c = a.at(i);
    if (!c.gm.IsDraw()) continue;
    uint8_t kind = kA813None;
    for (uint32_t k = 0; k < 4 && r.hdr.Valid(); ++k) {
      if (!(c.gm.color_used >> k & 1u) || !c.gm.color[k].Same(r.hdr)) continue;
      const bool alpha_w = (c.gm.write_mask >> (k * 4 + 3) & 1u) != 0;
      if (k == 0 && c.gm.blend && N5BlendReadsDstAlpha(c.gm.blend0)) kind = kA813Dst;
      else if (alpha_w && c.gm.blend) kind = kA813Rmw;
      else if (alpha_w) kind = kA813Kill;
      break;
    }
    if (kind == kA813None) {
      if ((r.g823 && c.gm.SampleMask(r.g823)) || (p.g823b && c.gm.SampleMask(p.g823b))) kind = kA813S823;
      else if (p.g849 && c.gm.SampleMask(p.g849)) kind = kA813S849;
    }
    if (kind != kA813None) {
      e.kind = kind;
      e.index = uint32_t(i);
      e.phase = i < p.phase.size() ? p.phase[i] : quest_nfg::kPhUnknown;
      e.ps = c.gm.ps;
      return e;
    }
  }
  return e;
}

// ---- the step-0 census accumulator (nfg_census.inc's line) -------------------------------------------
struct N5CensusAcc {
  uint64_t frames = 0, lamp_frames = 0;
  uint64_t nolite = 0;  // census frames left out: no 1:1 lite view of the records
  uint64_t pairs = 0, unpaired = 0, unpaired_mark = 0, lamp_vs[7] = {}, other_family = 0, state_bad = 0, segs = 0;
  uint64_t inblock_other = 0, sun_adjacent = 0, gt128 = 0, xcheck_miss = 0;
  uint64_t emis_draws = 0, emis_link = 0, emis_refused = 0;
  uint64_t a813[kA813Count] = {};
  std::vector<std::pair<uint64_t, uint32_t>> other_ps, inblock_ps, a813_ps;  // a813_ps: (kind << 56 ^ ps, phase)
  std::vector<std::pair<uint64_t, uint32_t>> l_other;  // Light-phase "other" draws: (key = ps, count)
  std::vector<std::pair<uint64_t, uint32_t>> l_other_flags;  // (ps, dw | st << 1 | blend0 << 8) first seen
  void AddPlan(const N5Plan& p) {
    ++frames;
    if (!p.pairs.empty()) ++lamp_frames;
    pairs += p.pairs.size();
    unpaired += p.unpaired_contrib;
    unpaired_mark += p.unpaired_mark;
    for (int k = 0; k < 7; ++k) lamp_vs[k] += p.lamp_vs[k];
    other_family += p.other_family;
    state_bad += p.state_bad;
    segs += p.runs;
    inblock_other += p.inblock_other;
    if (p.sun_adjacent) ++sun_adjacent;
    if (p.gt128) ++gt128;
    xcheck_miss += p.xcheck_miss;
    for (const auto& e : p.other_ps)
      for (uint32_t k = 0; k < e.second; ++k) N5TallyHash(other_ps, e.first, 8);
    for (const auto& e : p.inblock_ps)
      for (uint32_t k = 0; k < e.second; ++k) N5TallyHash(inblock_ps, e.first, 8);
  }
};
// Emissive links: adjacent emissive draws (no command between) with the same PS and blend word, no depth write - the
// runs EM could merge under afull_x (an upper bound: the A-full link rules are not evaluated here).
template <typename Access>
uint32_t N5EmisLinks(const Access& a, const quest_nfg::NfgFramePlan& p, const uint64_t* list, uint32_t n_list) {
  uint32_t links = 0;
  const size_t n = a.size();
  for (size_t i = 1; i < n; ++i) {
    if (p.phase.size() <= i || p.phase[i] != quest_nfg::kPhLight || p.phase[i - 1] != quest_nfg::kPhLight) continue;
    const quest_nfg::NfgCmd& x = a.at(i - 1);
    const quest_nfg::NfgCmd& y = a.at(i);
    if (!x.gm.IsDraw() || !y.gm.IsDraw()) continue;
    if (!quest_nfg::NfgIsEmissive(x.gm.ps, list, n_list) || x.gm.ps != y.gm.ps) continue;
    if (x.gm.blend0 != y.gm.blend0 || x.gm.depth_write || y.gm.depth_write) continue;
    ++links;
  }
  return links;
}

// =====================================================================================================================
// ---- (S0) D: the planner ----------------
// N5DScan = N5DFrameFactsOf (the frame, the block's head / tail, foreign draws inside it) + N5DClassify (per pair of the
// plan, title order: LEFT by role / state / family, else the support (n5_list.h N5DSupportOf: the r_eff ball or the
// cone-segment ball), its footprint per eye (N5NdcBallRaw + the eye's shift + kN5FpMargin, as px rects), NEAR when
// unbounded in either eye or a rect covers >= T of the eye, else FAR; the FAR lamps' tile lists (n5_list.h
// N5DBuildTileLists), whose overflow victims become NEAR). No latch, no segcap, no short rule, no clip gate. Whole-
// frame refusals (the frame stays title, not mixing): a diagnostic frame, the carrier, a foreign draw in the block, no
// view, the tile table, an overflow without victims. The classes are computed on refused frames too (the census).
// The device (n5.inc N5WalkEnd, gta4_quest_n5 512) and the simulator (quest/tools/n5/n5d_sim.cpp, on the dump lines)
// call the same N5DClassify.
inline constexpr uint32_t kN5DFamilies = 0x1Eu;  // ps4 | ps5 | ps6 | ps9 (1 << NdFamily): the census lap's families
inline constexpr double kN5DTDefault = 0.125;    // the first T (0.125 of the eye ~ 268 k px)
enum N5DClass : uint8_t { kN5DFar = 0, kN5DNear, kN5DLeft, kN5DClassCount };
inline constexpr char kN5DClassChar[kN5DClassCount] = {'F', 'N', 'L'};
enum N5DLeftWhy : uint8_t { kDlCookie = 0, kDlOther, kDlShadow, kDlState, kDlFam, kDlRegs, kDlWhyCount };
inline constexpr const char* kN5DLeftNames[kDlWhyCount] = {"cookie", "other", "shadow", "state", "fam", "regs"};
enum N5DNearWhy : uint8_t { kDnUnbounded = 0, kDnArea, kDnVictim, kDnView, kDnWhyCount };
inline constexpr const char* kN5DNearNames[kDnWhyCount] = {"unb", "area", "victim", "view"};
enum N5DRefuse : uint8_t { kDrOk = 0, kDrEmpty, kDrFrame, kDrCarrier, kDrForeign, kDrView, kDrTiles, kDrOverflow,
                           kDrCount };
inline constexpr const char* kN5DRefuseNames[kDrCount] = {"ok",   "empty", "frame", "carrier",
                                                          "foreign", "view", "tiles", "overflow"};
// The frame's facts the classes do not depend on (the dump carries them: the simulator has no command list).
struct N5DFrameFacts {
  bool frame_ok = true;    // not a diagnostic / ceiling frame
  bool carrier_ok = true;  // exactly one carrier, before the block
  bool view_ok = true;     // the eye's image size / viewport are known
  uint32_t foreign = 0;    // draws inside [head, tail] that are no lamp-role draw (sep runs included)
  uint32_t unpaired = 0;   // lamp-role draws inside [head, tail] in no pair (title in place, as LEFT)
  uint32_t head = kN5NoIndex, tail = kN5NoIndex;  // command indices: the first pair's mark, the last pair's contribution
};
// From the scanned list and its plan (N5ScanInto's pairs / carrier): head / tail, the foreign and unpaired draws.
inline void N5DFrameFactsOf(const std::vector<N5Cmd>& c, const N5Plan& p, bool frame_ok, N5DFrameFacts& f,
                            std::vector<uint8_t>& used) {
  f = N5DFrameFacts{};
  f.frame_ok = frame_ok;
  f.carrier_ok = p.carrier_ok;
  if (p.pairs.empty()) return;
  f.head = p.pairs.front().mark;
  f.tail = p.pairs.back().contrib;
  const size_t b = p.pairs.front().mark_pos, e = std::min<size_t>(p.pairs.back().contrib_pos, c.size() - 1);
  used.assign(c.size(), 0);
  for (const N5Pair& pr : p.pairs) used[pr.mark_pos] = used[pr.contrib_pos] = 1;
  for (size_t i = b; i <= e; ++i) {
    if (c[i].sep) {
      f.foreign += c[i].draws;
    } else if (c[i].kind == N5Kind::kDraw && !used[i]) {
      if (c[i].role == N5Role::kMark || c[i].role == N5Role::kContrib) ++f.unpaired;
      else ++f.foreign;
    }
  }
}
// The LEFT reason of a pair (kDlWhyCount: not LEFT). The order: cookie, other PS, shadow lamps, the R2 1.2 state (and
// the vs kinds of an ordinary pair), the family switch, the registers.
inline uint8_t N5DLeftOf(const N5Pair& pr, bool regs, uint32_t families) {
  if (pr.family == 5) return kDlCookie;
  if (pr.family == 0xFF) return kDlOther;
  if (pr.mark_vs == 2 || pr.mark_vs == 5 || pr.contrib_vs == 6) return kDlShadow;
  if ((pr.mark_vs != 1 && pr.mark_vs != 4) || pr.contrib_vs != 3 || pr.state != kStOk) return kDlState;
  if (pr.family > 31 || !(families >> pr.family & 1u)) return kDlFam;
  if (!regs) return kDlRegs;
  return kDlWhyCount;
}
// The footprint of a support ball through the mark's c8..c11 per eye: px rects (continuous; the eye's shift as
// N5NdcShift - 1.25 |o| / w_min both signs, right eye only, + kN5FpMargin), the clipped area as a share of the eye, the
// view-w range. false: unbounded (w_min <= kN5FpWNear somewhere on the ball, or not finite).
struct N5DFoot {
  double px[2][4] = {};
  double area[2] = {0.0, 0.0};
  double wmin = 0.0, wmax = 0.0;
};
inline bool N5DFootOf(const float m[16], const double c[3], double r, const N5View& v, uint32_t mut, N5DFoot& f) {
  double raw[5];
  if (!N5NdcBallRaw(m, c, r, raw)) return false;
  const double W = double(v.width), H = double(v.height);
  const double margin = (mut & kN5DMutNoMargin) ? 0.0 : kN5FpMargin;
  const double k = (mut & kN5DMutShiftHalf) ? 0.5 : 1.25;                       // (host-test mutations only)
  const double vx = (mut & kN5DMutNoViewport) ? 0.0 : double(v.vx), vy = (mut & kN5DMutNoViewport) ? 0.0 : double(v.vy);
  for (int e = 0; e < 2; ++e) {
    const bool shift = e == 1 && v.right && !(mut & kN5DMutNoShift);
    const double o0 = shift ? double(v.o[0]) : 0.0, o1 = shift && !(mut & kN5DMutNoO1) ? double(v.o[1]) : 0.0;
    const double sx = k * std::fabs(o0) / raw[4] + margin, sy = k * std::fabs(o1) / raw[4] + margin;
    const double n0 = raw[0] - sx, n1 = raw[1] - sy, n2 = raw[2] + sx, n3 = raw[3] + sy;
    const double xa = vx + (n0 + 1.0) * double(v.vw) * 0.5, xb = vx + (n2 + 1.0) * double(v.vw) * 0.5;
    const double ya = vy + (n1 + 1.0) * double(v.vh) * 0.5, yb = vy + (n3 + 1.0) * double(v.vh) * 0.5;
    f.px[e][0] = std::min(xa, xb);
    f.px[e][2] = std::max(xa, xb);
    f.px[e][1] = std::min(ya, yb);
    f.px[e][3] = std::max(ya, yb);
    for (int k = 0; k < 4; ++k)
      if (!std::isfinite(f.px[e][k])) return false;
    const double cw = std::max(0.0, std::min(f.px[e][2], W) - std::max(f.px[e][0], 0.0));
    const double ch = std::max(0.0, std::min(f.px[e][3], H) - std::max(f.px[e][1], 0.0));
    f.area[e] = W > 0.0 && H > 0.0 ? cw * ch / (W * H) : 1.0;
  }
  const double aw[3] = {m[3], m[7], m[11]};
  const double nw = std::sqrt(aw[0] * aw[0] + aw[1] * aw[1] + aw[2] * aw[2]);
  const double wc = aw[0] * c[0] + aw[1] * c[1] + aw[2] * c[2] + double(m[15]);
  f.wmin = wc - r * nw;
  f.wmax = wc + r * nw;
  return std::isfinite(f.wmin) && std::isfinite(f.wmax);
}
struct N5DLampIn {
  bool regs = false;  // the contribution's VS c208..c219 and the mark's c8..c11 were read
  bool baked = false;  // (BAKE pilot, quest/bake/bake_field.h) its contribution hashes to a lamp of the loaded field
  // (LAMPVOL K1, gta4_quest_lamp_vol / debug.gta4.lampvol; n5.inc N5WalkEnd sets it) the pair is a PS12 light volume
  // (contribution PS 0x2673E2AF61956ECD, family 0xFF) the lever removes: FAR, off the list, `dropped` - live B's role
  // skip removes its mark AND contribution, nothing draws it (gta4_quest_dof 0 zeroes its only output)
  bool drop = false;
  // (LAMPVOL K2, gta4_quest_lamp_max) a LEFT pair's src was read for its rank only (regs stays false: its class does
  // not read it); id: the pair's identity across frames (0 = none: no hysteresis), the caller's key of src
  bool rank_regs = false;
  uint64_t id = 0;
  N5LampSrc src;      // (family from the plan pair)
};
struct N5DIn {
  N5View view;                       // the eye image, the mark's viewport (physical px), the right eye's o
  double T = kN5DTDefault;           // NEAR at a rect >= T of the eye (either eye); > 1: never by area (T = inf)
  uint32_t families = kN5DFamilies;  // gta4_quest_n5_families
  bool cone = true;                  // the cone-segment ball for ps4 / ps9
  N5DListIn list;                    // the head's PS constants, control, bins, victims (list.view = view)
  // (LAMPVOL K2) the limit of title-drawn pairs (NEAR + LEFT cookie / other / fam / regs; shadow and state pairs never
  // counted, never cut): 0 = none (nothing below runs); keep_prev: the ids the previous frame kept (sorted; null =
  // no hysteresis), their rank times keep_mul
  uint32_t lamp_max = 0;
  const std::vector<uint64_t>* keep_prev = nullptr;
  double keep_mul = 1.25;
};
struct N5DPairOut {
  uint8_t cls = kN5DLeft, why = kDlRegs;  // the class and its reason (LEFT: N5DLeftWhy, NEAR: N5DNearWhy, FAR: 0)
  uint8_t cone = kN5DConeNone;
  bool unb_ball = false, unb_sup = false;  // unbounded with the r_eff ball / with the support used
  float area[2] = {0.0f, 0.0f};
  uint32_t tiles = 0;                      // FAR: its tiles (the eye union)
  int32_t pos = -1;                        // FAR: its list position (-1: off screen / dropped)
  uint8_t demote = 0xFF;                   // (S2) live B: the record-time reason this FAR pair left B (N5DDemote: its
                                           // class became LEFT, title in place); 0xFF none
  bool baked = false;                      // (BAKE pilot) FAR off the list (pos -1): skipped by B, lit by the field
  // (LAMPVOL) FAR off the list (pos -1) removed by the lamp lever: skipped by B, drawn by nobody; cut: by K2 (the limit,
  // was NEAR / LEFT), else by K1 (a PS12 light volume). rank (K2 only, 0 off it): screen share x brightness; +inf =
  // never cut (camera inside the volume, no footprint)
  bool dropped = false, cut = false;
  double rank = 0.0;
};
struct N5DPlan {
  uint8_t refuse = kDrEmpty;
  N5DFrameFacts facts;
  std::vector<N5DPairOut> pair;
  std::array<uint32_t, kN5DClassCount> n{};
  uint32_t far_off = 0;  // FAR lamps with no tile on the image (the baked ones not counted)
  // (BAKE pilot, quest/bake/bake_field.h) n_baked: the pairs classified FAR-baked (off the list, never in B - the field
  // draw lights them); bake_left: field lamps whose pair is LEFT (title in place) - the caller then classifies the frame
  // again without the field (a LEFT field lamp would be lit twice)
  uint32_t n_baked = 0, bake_left = 0;
  // (LAMPVOL) n_drop: the pairs K1 removed; n_cut: the pairs K2 cut (both FAR, pos -1, `dropped`; counted in n[FAR] and
  // in far_off, so CX89's listed + far_off == far and set == 2 far hold); cut_cand: K2's candidates; lamp_max: the limit
  // this plan used; keep: the ids K2 kept (sorted; the caller's keep_prev of the next frame)
  uint32_t n_drop = 0, n_cut = 0, cut_cand = 0, lamp_max = 0;
  std::vector<uint64_t> keep;
  std::vector<std::pair<double, uint32_t>> cut_scratch;
  std::array<uint32_t, kDlWhyCount> left_why{};
  std::array<uint32_t, kDnWhyCount> near_why{};
  std::array<uint32_t, kN5DConeCount> cone{};
  uint32_t unb_ball = 0, unb_sup = 0;  // non-LEFT lamps unbounded before / after the cone bound
  bool or_left0 = false, or_strict = false;  // O-N5 eligibility: no LEFT / unpaired; and no NEAR
  N5DList list;
  std::vector<N5DListLamp> ll;  // the FAR candidates offered to the list (title order)
  std::vector<uint32_t> ll_pair;
  std::string ClassString() const {
    std::string s(pair.size(), '?');
    for (size_t k = 0; k < pair.size(); ++k) s[k] = pair[k].cls < kN5DClassCount ? kN5DClassChar[pair[k].cls] : '?';
    return s;
  }
};
// ---- (LAMPVOL K2) the limit of title-drawn lamp pairs by rank ---------------------------------------------------------
// The brightness of a lamp: max(colour.rgb) x colour.w of its contribution's c[b + 11] (the VS's v4 = col.xyz * col.www);
// not finite / negative: 1 (unknown - the area alone).
inline double N5DLampBright(const N5LampSrc& s) {
  const double m =
      std::max({double(s.vs[11][0]), double(s.vs[11][1]), double(s.vs[11][2])}) * double(s.vs[11][3]);
  return std::isfinite(m) && m >= 0.0 ? m : 1.0;
}
// The rank of a pair whose support footprint is fs (bounded): the larger eye's screen share x the brightness.
inline double N5DRankOf(const N5DFoot& fs, const N5LampSrc& s) {
  const double r = std::max(fs.area[0], fs.area[1]) * N5DLampBright(s);
  return std::isfinite(r) && r >= 0.0 ? r : std::numeric_limits<double>::infinity();
}
// K2's candidates: NEAR (every reason) and LEFT cookie / other / fam / regs; never a dropped pair, a shadow pair (its
// mark / contribution are the shadow volume's) or a state pair (its stencil use is not the ordinary pair's).
inline bool N5DCutCandidate(const N5DPairOut& o) {
  if (o.dropped || o.cls == kN5DFar) return false;
  if (o.cls == kN5DNear) return true;
  return o.why == kDlCookie || o.why == kDlOther || o.why == kDlFam || o.why == kDlRegs;
}
// After the classes, the list and its victims: when more than in.lamp_max candidates remain, the ones past the
// lamp_max best ranks (rank x keep_mul for an id the previous frame kept; ties: title order) become FAR, pos -1,
// dropped + cut - live B's role skip removes them like K1's. A rank of +inf is never cut (more such pairs than the
// limit: all kept). out.keep: the kept candidates' ids (sorted, without 0).
// DIAGNOSTIC (debug.gta4.lampmax_unb 1, read by n5.inc N5LampLever; picture wrong on purpose): the +inf ranks
// (unbounded / view pairs) are cut too, past the limit - prices the pairs K2 never touches.
inline std::atomic<bool> g_n5d_cut_inf{false};
inline void N5DCutApply(const std::vector<N5DLampIn>& lamps, const N5DIn& in, N5DPlan& out) {
  auto& cand = out.cut_scratch;
  cand.clear();
  for (size_t k = 0; k < out.pair.size(); ++k) {
    const N5DPairOut& o = out.pair[k];
    if (!N5DCutCandidate(o)) continue;
    double r = o.rank;
    const uint64_t id = k < lamps.size() ? lamps[k].id : 0;
    if (id && in.keep_prev && std::binary_search(in.keep_prev->begin(), in.keep_prev->end(), id)) r *= in.keep_mul;
    cand.emplace_back(r, uint32_t(k));
  }
  out.cut_cand = uint32_t(cand.size());
  if (cand.size() > in.lamp_max) {
    std::sort(cand.begin(), cand.end(), [](const std::pair<double, uint32_t>& a, const std::pair<double, uint32_t>& b) {
      return a.first > b.first || (a.first == b.first && a.second < b.second);
    });
    for (size_t i = in.lamp_max; i < cand.size(); ++i) {
      if (std::isinf(cand[i].first) && !g_n5d_cut_inf.load(std::memory_order_relaxed)) continue;
      N5DPairOut& o = out.pair[cand[i].second];
      o.cls = kN5DFar;
      o.why = 0;
      o.pos = -1;
      o.tiles = 0;
      o.dropped = o.cut = true;
      ++out.n_cut;
    }
  }
  for (const auto& c : cand) {
    const uint64_t id = c.second < lamps.size() ? lamps[c.second].id : 0;
    if (id && !out.pair[c.second].cut) out.keep.push_back(id);
  }
  std::sort(out.keep.begin(), out.keep.end());
  out.keep.erase(std::unique(out.keep.begin(), out.keep.end()), out.keep.end());
}
// (LAMPVOL K2) a pair's identity across frames: its family, contribution VS kind and lamp centre (c[b + 1].xyz,
// rounded to 1/8 unit: the same street lamp gives the same key from frame to frame; the colour / intensity, which
// flicker, are not part of it). Never 0 (0 = no identity).
inline uint64_t N5DLampId(const N5Pair& pr, const N5LampSrc& s) {
  uint64_t h = 1469598103934665603ull;
  const auto mix = [&h](uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      h ^= (v >> (8 * i)) & 0xFFu;
      h *= 1099511628211ull;
    }
  };
  mix(pr.family);
  mix(pr.contrib_vs);
  for (int i = 0; i < 3; ++i) {
    const double q = std::round(double(s.vs[1][i]) * 8.0);
    mix(std::isfinite(q) && std::fabs(q) < 9.0e15 ? uint64_t(int64_t(q)) : 0x7FF0000000000000ull);
  }
  return h ? h : 1u;
}
// (LAMPVOL) a lever property's value: __system_property_get's buffer and length -> -1 unset (empty, or not a decimal
// number: the cvar decides), else the number (at most 1000000).
// (q3s A/B) "ab:<v>": *ab = true and <v> parsed (v applies only in phase 1 of quest/xr/q3s_ab.h, phase 0 = off)
inline int32_t N5DLeverProp(const char* s, int len, bool* ab = nullptr) {
  if (ab) *ab = false;
  if (ab && s && len >= 3 && s[0] == 'a' && s[1] == 'b' && s[2] == ':') {
    const int32_t v = N5DLeverProp(s + 3, len - 3, nullptr);
    *ab = v >= 0;
    return v;
  }
  if (len <= 0 || !s || s[0] < '0' || s[0] > '9') return -1;
  uint32_t v = 0;
  for (int i = 0; i < len && s[i]; ++i) {
    if (s[i] < '0' || s[i] > '9') return -1;
    v = std::min<uint32_t>(v * 10u + uint32_t(s[i] - '0'), 1000000u);
  }
  return int32_t(v);
}
// The lever's value this frame: the property when set (an ab: one only in phase 1, else 0), the cvar otherwise.
inline uint32_t N5DLeverValue(int32_t prop, bool ab, bool phase, uint32_t cvar) {
  if (prop < 0) return cvar;
  return ab && !phase ? 0u : uint32_t(prop);
}
inline void N5DClassify(const N5DFrameFacts& f, const std::vector<N5Pair>& pairs, const std::vector<N5DLampIn>& lamps,
                        const N5DIn& in, N5DPlan& out) {
  out.facts = f;
  out.pair.assign(pairs.size(), N5DPairOut{});
  out.n.fill(0);
  out.far_off = 0;
  out.n_baked = out.bake_left = 0;
  out.n_drop = out.n_cut = out.cut_cand = 0;
  out.lamp_max = in.lamp_max;
  out.keep.clear();
  constexpr double kInf = std::numeric_limits<double>::infinity();
  out.left_why.fill(0);
  out.near_why.fill(0);
  out.cone.fill(0);
  out.unb_ball = out.unb_sup = 0;
  out.ll.clear();
  out.ll_pair.clear();
  N5DListIn li = in.list;
  li.view = in.view;
  const uint32_t mut = li.mut;
  const uint32_t tiles_x = (in.view.width + kN5DTilePx - 1) / kN5DTilePx;
  const uint32_t tiles_y = (in.view.height + kN5DTilePx - 1) / kN5DTilePx;
  for (size_t k = 0; k < pairs.size(); ++k) {
    N5DPairOut& o = out.pair[k];
    if (k < lamps.size() && lamps[k].drop) [[unlikely]] {
      // (LAMPVOL K1) a PS12 light volume the lever removes: FAR, off the list - live B's role skip removes its mark
      // and contribution, nothing draws it; no footprint, no tile, no list position (the BAKE path without the field)
      o.cls = kN5DFar;
      o.why = 0;
      o.pos = -1;
      o.dropped = true;
      ++out.n_drop;
      continue;
    }
    const bool regs = k < lamps.size() && lamps[k].regs;
    const uint8_t left = N5DLeftOf(pairs[k], regs, in.families);
    if (left < kDlWhyCount) {
      o.cls = kN5DLeft;
      o.why = left;
      if (k < lamps.size() && lamps[k].baked) ++out.bake_left;
      if (in.lamp_max) [[unlikely]] {
        // (LAMPVOL K2) its rank from the src read for it (n5.inc: cookie / other / fam pairs); no src, no radius or
        // unbounded: +inf (never cut)
        o.rank = kInf;
        if (k < lamps.size() && lamps[k].rank_regs) {
          N5LampSrc src = lamps[k].src;
          src.family = pairs[k].family;
          const N5DSupport s = N5DSupportOf(src, in.cone, mut);
          N5DFoot fl;
          if (s.ok && f.view_ok && N5DFootOf(src.mark_vp, s.c, s.r, in.view, mut, fl)) o.rank = N5DRankOf(fl, src);
        }
      }
      continue;
    }
    if (lamps[k].baked) {
      // (BAKE pilot) a field lamp: FAR, off the list - live B's role skip removes its mark and contribution, the
      // field draw after B lights it; no footprint, no tile, no list position
      o.cls = kN5DFar;
      o.why = 0;
      o.pos = -1;
      o.baked = true;
      ++out.n_baked;
      continue;
    }
    N5LampSrc src = lamps[k].src;
    src.family = pairs[k].family;
    const N5DSupport s = N5DSupportOf(src, in.cone, mut);
    o.cone = s.cone;
    if (in.lamp_max) [[unlikely]] o.rank = kInf;  // (LAMPVOL K2: no radius / view / bounded support: never cut)
    if (!s.ok) {
      o.cls = kN5DLeft;
      o.why = kDlRegs;
      continue;
    }
    if (!f.view_ok) {
      o.cls = kN5DNear;
      o.why = kDnView;
      continue;
    }
    N5DFoot fb, fs;
    const double cb[3] = {double(src.vs[1][0]), double(src.vs[1][1]), double(src.vs[1][2])};
    o.unb_ball = !N5DFootOf(src.mark_vp, cb, s.r_ball, in.view, mut, fb);
    o.unb_sup = !N5DFootOf(src.mark_vp, s.c, s.r, in.view, mut, fs);
    if (o.unb_sup) {
      o.cls = kN5DNear;
      o.why = kDnUnbounded;
      continue;
    }
    if (in.lamp_max) [[unlikely]] o.rank = N5DRankOf(fs, src);
    o.area[0] = float(fs.area[0]);
    o.area[1] = float(fs.area[1]);
    if (fs.area[0] >= in.T || fs.area[1] >= in.T) {
      o.cls = kN5DNear;
      o.why = kDnArea;
      continue;
    }
    o.cls = kN5DFar;
    o.why = 0;
    N5DListLamp l;
    l.id = uint32_t(k);
    l.wmin = fs.wmin;
    l.wmax = fs.wmax;
    for (int e = 0; e < 2; ++e) l.rect[e] = N5DTileRect(fs.px[e], tiles_x, tiles_y);
    out.ll.push_back(l);
    out.ll_pair.push_back(uint32_t(k));
  }
  // the sources of the list lamps (after the vector stopped growing): the caller's lamps (src.family from the pair)
  for (size_t i = 0; i < out.ll.size(); ++i) out.ll[i].src = &lamps[out.ll_pair[i]].src;
  // (the list reads src->family for its flags: the pair's family is the one the scan judged; lamps[k].src.family is
  // set by the caller to the same value - N5DScan / the simulator)
  if (f.view_ok) {
    N5DBuildTileLists(out.ll, li, out.list);
  } else {
    out.list = N5DList{};
    out.list.why = kDlwTiles;
  }
  for (uint32_t v : out.list.victims) {
    N5DPairOut& o = out.pair[out.ll_pair[v]];
    o.cls = kN5DNear;
    o.why = kDnVictim;
  }
  for (uint32_t pos = 0; pos < uint32_t(out.list.lamp.size()); ++pos) {
    N5DPairOut& o = out.pair[out.ll_pair[out.list.lamp[pos]]];
    o.pos = int32_t(pos);
    o.tiles = out.list.ntiles[out.list.lamp[pos]];
  }
  // (LAMPVOL K2) the limit of title-drawn pairs (after the victims: an overflow victim is a NEAR candidate too)
  if (in.lamp_max) [[unlikely]] N5DCutApply(lamps, in, out);
  bool any_unpaired = f.unpaired > 0;
  for (const N5DPairOut& o : out.pair) {
    ++out.n[o.cls];
    if (o.cls == kN5DLeft) ++out.left_why[o.why];
    if (o.cls == kN5DNear) ++out.near_why[o.why];
    if (o.cls == kN5DFar && o.pos < 0 && !o.baked) ++out.far_off;
    if (o.cls != kN5DLeft) {
      ++out.cone[o.cone];
      out.unb_ball += o.unb_ball ? 1u : 0u;
      out.unb_sup += o.unb_sup ? 1u : 0u;
    }
  }
  out.or_left0 = !out.n[kN5DLeft] && !any_unpaired;
  out.or_strict = out.or_left0 && !out.n[kN5DNear];
  if (pairs.empty()) out.refuse = kDrEmpty;
  else if (!f.frame_ok) out.refuse = kDrFrame;
  else if (!f.carrier_ok) out.refuse = kDrCarrier;
  else if (f.foreign) out.refuse = kDrForeign;
  else if (!f.view_ok) out.refuse = kDrView;
  else if (out.list.why == kDlwTiles) out.refuse = kDrTiles;
  else if (out.list.why == kDlwOverflow) out.refuse = kDrOverflow;
  else out.refuse = kDrOk;
}

// (S2) live B: the head's draw refusals (N5DRunAtHead's draw(): the frame stays title, nothing skipped) and the
// record-time reasons a FAR pair leaves B for the title in place (N5DBDemoteApply; L's record-time admission, n5.inc)
// (S3) kDbQuad: the tile quads could not be drawn (no nd layout / not the indexed descriptor backend, the carrier's VS
// is not vs0 / its banks or viewport unreadable / its coverage ambiguous, the quad pipeline / set / block failed or
// the pipeline cache full, the shared block not captured). Nothing is recorded for every reason checked before the
// carrier's state-only re-record; the one checked after it (the shared block the re-record bound: N5BindUbo's capture)
// leaves that re-record's binds and dynamic state in the command buffer and draws nothing (harmless: the draw-state
// cache is reset, the next title draw binds everything)
enum N5DBWhy : uint8_t { kDbOk = 0, kDbScope, kDbView, kDbCarrier, kDbAdm, kDbModule, kDbAlloc, kDbRec, kDbSc, kDbList,
                         kDbStencil, kDbQuad, kDbBake, kDbCount };
// (BAKE pilot) kDbBake: a frame with baked pairs whose field draw cannot be recorded (quest/bake/bake_draw.inc: no B
// draw to carry it, the field / ray map / objects / pipeline / block / set refused) - the frame stays title
inline constexpr const char* kN5DBWhyNames[kDbCount] = {"ok",  "scope", "view", "carrier", "adm",    "module",
                                                        "alloc", "rec",  "sc",   "list",    "stencil", "quad", "bake"};
inline constexpr const char* const* kN5DBWhyNamesP = kN5DBWhyNames + 1;  // (the line: every reason but ok)
enum N5DDemote : uint8_t { kDdStagemap = 0, kDdViews, kDdBanks, kDdConsts, kDdRaster, kDdScissor, kDdCount };
inline constexpr const char* kN5DDemoteNames[kDdCount] = {"stagemap", "views", "banks", "consts", "raster", "scissor"};
inline constexpr const char* const* kN5DDemoteNamesP = kN5DDemoteNames;
// O-N5 on live B: why a sampled frame gave no sample (N5DAcc::or_skip, the n5d-plan line's dskip[]). At the head (the
// frame is the title's in every case): diag - a diagnostic / probe frame or the head not the plan's command; ptr - a
// role or title command not the very one the plan indexed; scope - the open scope is not B's (one RGBA16F colour, depth
// attached, 1 sample, no reflection / temporal); renamed - its colour / depth view is not the surface's own (the twins
// copy the surface image); adm - not the lod0 admission or no sun stencil; view - the eye image differs from the
// plan's; bdiag - a diagnostic arm is latched (B's picture is wrong by design); title - a title command of the block
// was recorded outside the sampled surfaces, under a diagnostic, or never reached its hook (V would re-record a command
// the real block did not draw there). At V: seed - the twins not seeded / foveated / no compare objects; draw - V's B
// draw refused (draw()'s reason, as live); rerec - a title command's re-record into the twins failed.
enum N5DOrSkip : uint8_t { kDoDiag = 0, kDoPtr, kDoScope, kDoRenamed, kDoAdm, kDoView, kDoBdiag, kDoTitle, kDoSeed,
                           kDoDraw, kDoRerec, kDoFov, kDoCount };
inline constexpr const char* kN5DOrSkipNames[kDoCount] = {"diag",  "ptr",   "scope", "renamed", "adm",   "view",
                                                          "bdiag", "title", "seed",  "draw",    "rerec", "fov"};
static_assert(kDoCount == 12, "N5DAcc::or_skip");
// ---- (S2) live B's record-time admission: a FAR pair that fails it leaves B (title in place) ------------------
// L's record-time rules (n5.inc N5WalkEnd's verdict: N5RecordAdmit's stage map, views / samplers, banks, frame
// constants, raster), judged per FAR pair against the carrier and the list header (n5.inc), plus ONE window scissor for
// the B draw (the first B pair's; the title draws each lamp through its own). demote[k] = the N5DDemote reason of pair k
// (0xFF: none). Each such FAR pair becomes LEFT (recorded in place after the B draw - not mixing: the chunk holds no
// title lamp), p.n moves FAR -> LEFT, and the list is built again from the listed lamps minus the demoted ones
// (N5DBuildTileLists: fewer lamps can make no new victim; the victims of the first build stay NEAR). The plan as the
// dump / the n5d-plan line saw it (N5DAcc::Add) is the classifier's: the caller applies this after both. Returns the
// pairs demoted.
inline uint32_t N5DBDemoteApply(N5DPlan& p, const std::vector<uint8_t>& demote, const N5DListIn& li_in,
                                const N5View& view, std::vector<N5DListLamp>& ll_scratch,
                                std::vector<uint32_t>& pair_scratch) {
  uint32_t n = 0;
  for (size_t k = 0; k < p.pair.size() && k < demote.size(); ++k) {
    N5DPairOut& o = p.pair[k];
    if (o.cls != kN5DFar || demote[k] == 0xFF) continue;
    o.cls = kN5DLeft;
    o.demote = demote[k];
    o.pos = -1;
    o.tiles = 0;
    --p.n[kN5DFar];
    ++p.n[kN5DLeft];
    ++n;
  }
  if (!n || p.list.why != kDlwOk) return n;
  // the listed lamps (list order = title order) still FAR
  ll_scratch.clear();
  pair_scratch.clear();
  for (uint32_t pos = 0; pos < uint32_t(p.list.lamp.size()); ++pos) {
    const uint32_t i = p.list.lamp[pos];
    const uint32_t k = p.ll_pair[i];
    if (p.pair[k].cls != kN5DFar) continue;
    ll_scratch.push_back(p.ll[i]);
    pair_scratch.push_back(k);
  }
  p.ll.swap(ll_scratch);
  p.ll_pair.swap(pair_scratch);
  N5DListIn li = li_in;
  li.view = view;
  N5DBuildTileLists(p.ll, li, p.list);
  for (N5DPairOut& o : p.pair)
    if (o.cls == kN5DFar) {
      o.pos = -1;
      o.tiles = 0;
    }
  for (uint32_t pos = 0; pos < uint32_t(p.list.lamp.size()); ++pos) {
    N5DPairOut& o = p.pair[p.ll_pair[p.list.lamp[pos]]];
    o.pos = int32_t(pos);
    o.tiles = p.list.ntiles[p.list.lamp[pos]];
  }
  // fail safe: a relist that is not ok or made a victim (a subset of the lamps cannot, by construction - never
  // trusted) refuses the frame: no B chunk is built, every pair stays title (a victim would be a FAR pair skipped and
  // never drawn; an empty list would read as "nothing to draw")
  if (p.list.why != kDlwOk || !p.list.victims.empty())
    p.refuse = (p.list.why == kDlwOverflow || !p.list.victims.empty()) ? kDrOverflow : kDrTiles;
  return n;
}
// The B draw's ONE window scissor: the reference key is the MAJORITY key of the LISTED FAR pairs still in B (pos >=
// 0, not demoted; a tie: the key met first in title order), and demote[k] = kDdScissor for every such listed pair
// whose contribution's scissor key differs. A FAR pair off the list (pos < 0: no tile on the image, it lights nothing
// - skipped, never drawn) takes no part: its scissor is moot. keys[k]: the pair's N5ScissorKey (any value for another
// pair). Returns the reference pair (the first listed pair with the majority key;
// SIZE_MAX: no listed FAR pair).
inline size_t N5DBScissorRule(const N5DPlan& p, const std::vector<uint64_t>& keys, std::vector<uint8_t>& demote) {
  const size_t n = std::min({p.pair.size(), keys.size(), demote.size()});
  const auto cand = [&](size_t k) { return p.pair[k].cls == kN5DFar && p.pair[k].pos >= 0 && demote[k] == 0xFF; };
  size_t ref = SIZE_MAX;
  uint32_t best = 0;
  for (size_t k = 0; k < n; ++k) {
    if (!cand(k)) continue;
    bool seen = false;  // (the key's first listed pair counts it; quadratic in the listed pairs, <= 255)
    for (size_t j = 0; j < k && !seen; ++j) seen = cand(j) && keys[j] == keys[k];
    if (seen) continue;
    uint32_t c = 0;
    for (size_t j = k; j < n; ++j) c += cand(j) && keys[j] == keys[k] ? 1u : 0u;
    if (c > best) {
      best = c;
      ref = k;
    }
  }
  if (ref == SIZE_MAX) return ref;
  for (size_t k = 0; k < n; ++k)
    if (cand(k) && keys[k] != keys[ref]) demote[k] = kDdScissor;
  return ref;
}
// the eye re-plan at the head: the walk end plans with the right-eye block of the PREVIOUS BeginFrame (N5WalkEnd runs
// before quest_stereo::BeginFrame); when the head's block differs (the game projection or the ipd changed), the frame's
// D plan is classified again with the head's eye (in: the walk end's N5DIn, its view's right / o replaced) and the walk
// end's record-time demotions. The B chunk (its role bits: the FAR pairs after the demotion) is already built, so the
// re-plan is used only when it keeps EVERY pair's class (FAR before the demotion, NEAR, LEFT) and the same demotions
// (the scissor rule re-run on the new list); then out holds the B list for the head's eye (packed by the caller).
// kDbView otherwise: the frame stays title, nothing skipped.
inline uint8_t N5DBReplanEye(const N5DPlan& p, const std::vector<N5Pair>& pairs, const std::vector<N5DLampIn>& lamps,
                             const N5DIn& in, const std::vector<uint64_t>& keys, const std::vector<uint8_t>& demote,
                             N5DPlan& out, std::vector<uint8_t>& dem2, std::vector<N5DListLamp>& ll_s,
                             std::vector<uint32_t>& pair_s) {
  N5DClassify(p.facts, pairs, lamps, in, out);
  if (out.refuse != kDrOk || out.pair.size() != p.pair.size() || demote.size() != p.pair.size()) return kDbView;
  for (size_t k = 0; k < p.pair.size(); ++k) {
    const uint8_t want = p.pair[k].demote != 0xFF ? uint8_t(kN5DFar) : p.pair[k].cls;
    if (out.pair[k].cls != want) return kDbView;
  }
  dem2.assign(demote.begin(), demote.end());
  for (uint8_t& d : dem2)
    if (d == kDdScissor) d = 0xFF;
  N5DBScissorRule(out, keys, dem2);
  if (dem2 != demote) return kDbView;
  N5DBDemoteApply(out, dem2, in.list, in.view, ll_s, pair_s);
  if (out.refuse != kDrOk || out.list.why != kDlwOk) return kDbView;
  return kDbOk;
}
// The sun's stencil test the B draw restores (S2, R2 1.2 / 1.4: d810 is 0xFF on geometry, 0x80 on sky): the carrier's
// own state must be it - one-sided, EQUAL, reference 1, compare mask 1 (the dynamic reference / compare mask
// BindCommonDrawState sets are the carrier's) - else the frame's B draw is refused `stencil` (never drawn without its
// sky cull's premise). The pipeline then writes nothing (KEEP, write mask 0).
inline constexpr uint32_t kCmpEqual = 2;
inline bool N5DSunStencil(uint32_t enable, uint32_t two_sided, uint32_t func, uint32_t ref, uint32_t mask) {
  return enable && !two_sided && func == kCmpEqual && (ref & 0xFFu) == 1u && (mask & 0xFFu) == 1u;
}

// ---- (S1) the role skip: one D chunk per frame, its per-command bitset ----------------------------------------
// D replaces L's (head, tail] range (n5_l.inc: every non-marker command of a chunk skipped) by a per-command bitset of
// ROLES: the marks and contributions of the pairs of the asked classes, nothing else - LEFT pairs, unpaired lamp-role
// draws, markers and (S2) the other class are recorded in place. The frame has ONE D chunk (head = the block's first
// mark, tail = its last contribution: N5DFrameFacts), built only on a frame the plan accepted (refuse == ok). The
// record loop arms it at its head's loop top (n5_l.inc N5AtCommand: the role commands' pointers checked before anything
// is skipped) and skips a command iff its bit is set and it is the very command the plan indexed. Arms: S1 = nearx (the
// NEAR class: nothing drawn in their place, a ceiling); S2 = live B (the FAR class, the B draw at the head).
// The ROLES of the asked pairs that are skipped (a mask: kN5DRoleMark | kN5DRoleContrib): nearx both; the C0
// discriminator nearc (ceiling 3) the contributions only - the marks recorded, so arm b keeps the marks' raster and
// drops the NEAR lit FS and blend (the mark cost = nearx - nearc); nearm (ceiling 4) the marks only.
enum N5DCeil : uint32_t { kN5DCeilOff = 0, kN5DCeilNearx = 1, kN5DCeilNearc = 3, kN5DCeilNearm = 4, kN5DCeilCount };
inline constexpr const char* kN5DCeilNames[kN5DCeilCount] = {"off", "nearx", "-", "nearc", "nearm"};
static_assert(N5DCeilLive(kN5DCeilNearx) && N5DCeilLive(kN5DCeilNearc) && N5DCeilLive(kN5DCeilNearm) &&
                  !N5DCeilLive(kN5DCeilOff) && !N5DCeilLive(2u) && !N5DCeilLive(kN5DCeilCount),
              "The live arms");
inline constexpr uint32_t kN5DRoleMark = 1u, kN5DRoleContrib = 2u, kN5DRoleBoth = kN5DRoleMark | kN5DRoleContrib;
// The classes an arm skips (a mask of 1 << N5DClass): nearx / nearc / nearm = NEAR.
inline uint32_t N5DCeilClasses(uint32_t ceil) { return N5DCeilLive(ceil) ? 1u << kN5DNear : 0u; }
// The roles an arm skips: nearx both, nearc the contributions, nearm the marks; 0 off / not built.
inline uint32_t N5DCeilRoles(uint32_t ceil) {
  return ceil == kN5DCeilNearx   ? kN5DRoleBoth
         : ceil == kN5DCeilNearc ? kN5DRoleContrib
         : ceil == kN5DCeilNearm ? kN5DRoleMark
                                 : 0u;
}
// (S2) the live arm's skipped classes and roles: live B = the FAR class, both roles (its lamps drawn by the B
// draw); a ceiling arm as above
inline uint32_t N5DLiveClasses(uint32_t ceil, bool b) { return b ? 1u << kN5DFar : N5DCeilClasses(ceil); }
inline uint32_t N5DLiveRoles(uint32_t ceil, bool b) { return b ? kN5DRoleBoth : N5DCeilRoles(ceil); }
// The commands skipped per role pair (the gate's factor: skip == set == N5DRolesPerPair x near).
inline uint32_t N5DRolesPerPair(uint32_t roles) {
  return (roles & kN5DRoleMark ? 1u : 0u) + (roles & kN5DRoleContrib ? 1u : 0u);
}
// Host-only mutations (n5d_test: each must fail the role-skip test; the renderer passes 0).
inline constexpr uint32_t kN5DSkipMutRange = 1u;  // L's (head, tail] range instead of the roles
inline constexpr uint32_t kN5DSkipMutMarks = 2u;  // the role's marks only (the contributions recorded)
inline constexpr uint32_t kN5DSkipMutClass = 4u;  // the classes inverted (every class but the asked ones)
inline constexpr uint32_t kN5DSkipMutLast = 8u;   // the last role pair left out
inline constexpr uint32_t kN5DSkipMutRole = 16u;  // the roles inverted (the marks for the contributions)
struct N5DSkip {
  uint32_t head = kN5NoIndex, tail = kN5NoIndex;  // the D chunk: the block's first mark, its last contribution
  uint32_t lamps = 0;                             // the role pairs
  uint32_t until = 0;                             // the last skipped command index (0: none)
  std::vector<uint32_t> cmds;                     // the role pairs' role commands (command indices, ascending)
  // the role check: con_n = the role commands (cmds, as armed) that are a plan pair's contribution - looked up in con,
  // every plan pair's contribution (ascending; independent of the class and the role selection). Computed here at the
  // build (N5LBuildChunks), not at the loop top: N5AtCommand only adds it when the chunk is done (skip_con; every
  // skipped command is an armed one, so with skip == set it is the skipped contributions' count)
  std::vector<uint32_t> con;
  uint32_t con_n = 0;
};
// The frame's D chunk from its plan: false (no chunk) unless the plan accepted the frame (refuse == ok), the pairs are
// the plan's and a role is asked. cls_mask: 1 << N5DClass of the skipped classes; roles: the commands of each such pair
// that are skipped (kN5DRoleMark / kN5DRoleContrib; nearx both, nearc the contributions, nearm the marks).
inline bool N5DSkipOf(const N5DPlan& p, const std::vector<N5Pair>& pairs, uint32_t cls_mask, uint32_t roles, N5DSkip& s,
                      uint32_t mut = 0) {
  s.cmds.clear();
  s.con.clear();
  s.con_n = 0;
  s.lamps = 0;
  s.until = 0;
  s.head = p.facts.head;
  s.tail = p.facts.tail;
  if (p.refuse != kDrOk || p.pair.size() != pairs.size() || pairs.empty() || s.head == kN5NoIndex ||
      s.tail == kN5NoIndex || s.tail < s.head || !(roles & kN5DRoleBoth))
    return false;
  if (mut & kN5DSkipMutClass) cls_mask = ~cls_mask & ((1u << kN5DClassCount) - 1u);
  if (mut & kN5DSkipMutRole) roles = ~roles & kN5DRoleBoth;
  for (const N5Pair& pr : pairs) s.con.push_back(pr.contrib);
  std::sort(s.con.begin(), s.con.end());
  size_t last = pairs.size();
  if (mut & kN5DSkipMutLast)
    for (size_t k = pairs.size(); k-- > 0;)
      if (p.pair[k].cls < kN5DClassCount && (cls_mask >> p.pair[k].cls & 1u)) {
        last = k;
        break;
      }
  for (size_t k = 0; k < pairs.size(); ++k) {
    const uint8_t c = p.pair[k].cls;
    if (c >= kN5DClassCount || !(cls_mask >> c & 1u) || k == last) continue;
    ++s.lamps;
    if (roles & kN5DRoleMark) s.cmds.push_back(pairs[k].mark);
    if ((roles & kN5DRoleContrib) && !(mut & kN5DSkipMutMarks)) s.cmds.push_back(pairs[k].contrib);
  }
  if (mut & kN5DSkipMutRange) {
    // (L's rule: every command of (head, tail]; the caller's model treats them as the chunk's)
    s.cmds.clear();
    for (uint32_t i = s.head + 1; i <= s.tail; ++i) s.cmds.push_back(i);
  }
  std::sort(s.cmds.begin(), s.cmds.end());
  s.cmds.erase(std::unique(s.cmds.begin(), s.cmds.end()), s.cmds.end());
  if (!s.cmds.empty()) s.until = s.cmds.back();
  for (uint32_t i : s.cmds) s.con_n += std::binary_search(s.con.begin(), s.con.end(), i) ? 1u : 0u;
  return true;
}
// O-N5 on live B, the title pairs V re-records after the B draw into the twins ("Oracle and control": the eligible
// share without LEFT / NEAR pairs is 0.000 at the h23 ghost - near_pf 6.4 - so every sample takes this path): exactly
// what live B records in place after its B draw - every command of the block [head, tail] whose role bit is NOT set
// (the FAR pairs' marks and contributions are B's), in command order: the NEAR / LEFT / demoted pairs' marks and
// contributions, unpaired lamp draws. kind(i): 0 a marker (recorded by live, draws nothing: not re-recorded), 1 a draw
// (re-recorded), 2 any other command (V could not re-record it as live records it: false, no sample), 3 a draw the
// record loop never records (its drop rule before the N5 head hook, N5DLiveDrop: live draws nothing for it, on title
// and live B frames alike - not re-recorded; `drop` gets it, the head hook proves it never reached a hook:
// N5DTitleDropAt; without `drop` it is refused as 2). out / drop: the command indices, ascending. False also for no
// chunk (head / tail unset or past n_cmds).
template <class Kind>
inline bool N5DOracleTitleCmds(const N5DSkip& s, size_t n_cmds, Kind&& kind, std::vector<uint32_t>& out,
                               std::vector<uint32_t>* drop) {
  out.clear();
  if (drop) drop->clear();
  if (s.head == kN5NoIndex || s.tail == kN5NoIndex || s.tail < s.head || s.tail >= n_cmds) return false;
  size_t j = 0;  // (s.cmds ascending)
  for (uint32_t i = s.head; i <= s.tail; ++i) {
    while (j < s.cmds.size() && s.cmds[j] < i) ++j;
    if (j < s.cmds.size() && s.cmds[j] == i) continue;
    const int k = kind(i);
    if (k == 3 && drop) {
      drop->push_back(i);
      continue;
    }
    if (k != 0 && k != 1) return false;
    if (k == 1) out.push_back(i);
  }
  return true;
}
template <class Kind>
inline bool N5DOracleTitleCmds(const N5DSkip& s, size_t n_cmds, Kind&& kind, std::vector<uint32_t>& out) {
  return N5DOracleTitleCmds(s, n_cmds, kind, out, nullptr);
}
// the record loop's draw-drop rule, mirrored for the oracle (graphics_system.cpp RecordNativeFrame, the block `if
// (draw_command && command.pipeline_state && command.pipeline_state->pixel_shader_resource) { .. if (skip) continue; }`
// BEFORE the N5 head hook; run_n5_tests.sh pins that block's text, so a change to it fails the host tests until this
// mirror is checked): a draw with a pixel shader is not recorded when gta4_native_skip_invisible_draws is on and it
// writes no depth, no stencil and no colour, or when its pixel shader hash matches a prefix of
// gta4_native_skip_pixel_shaders (default "2673E2AF": the deferred light volume PS 2673E2AF61956ECD that hangs Turnip -
// the d-title burst: a LEFT other-PS pair's contribution live never draws). The prefix list is parsed as the record
// loop parses it (1..16 hex digits each, an invalid entry ignored).
inline void N5DPsSkipParse(const std::string& setting, std::vector<std::pair<uint64_t, uint64_t>>& out) {
  out.clear();
  for (size_t begin = 0; begin < setting.size();) {
    size_t end = setting.find(',', begin);
    if (end == std::string::npos) end = setting.size();
    const size_t len = end - begin;
    uint64_t value = 0;
    bool valid = len > 0 && len <= 16;
    for (size_t k = begin; k < end && valid; ++k) {
      const char c = setting[k];
      const int digit = c >= '0' && c <= '9' ? c - '0'
                        : c >= 'A' && c <= 'F' ? c - 'A' + 10
                        : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
      if (digit < 0) valid = false;
      else value = value << 4 | uint64_t(digit);
    }
    if (valid) {
      const uint32_t shift = uint32_t(64 - 4 * len);
      const uint64_t mask = shift == 64 ? 0 : ~uint64_t(0) << shift;
      out.emplace_back(shift == 64 ? 0 : value << shift, mask);
    }
    begin = end + 1;
  }
}
inline bool N5DPsSkipHit(uint64_t ps_hash, const std::vector<std::pair<uint64_t, uint64_t>>& list) {
  bool skip = false;
  for (const auto& [value, mask] : list) skip |= (ps_hash & mask) == value;
  return skip;
}
// has_ps: the draw has a pixel shader (the rule's guard); invisible_on: gta4_native_skip_invisible_draws; depth /
// stencil / colour: the draw's writes as the record loop computes them; ps_hit: N5DPsSkipHit.
inline bool N5DLiveDrop(bool has_ps, bool invisible_on, bool depth, bool stencil, bool colour, bool ps_hit) {
  if (!has_ps) return false;
  return (invisible_on && !depth && !stencil && !colour) || ps_hit;
}
// Arms the bitset (sized to the frame's commands by the caller, all 0): the bits of s.cmds inside it; the count set.
inline uint32_t N5DArmSkip(const N5DSkip& s, std::vector<uint8_t>& skip) {
  uint32_t n = 0;
  for (uint32_t i : s.cmds)
    if (i < skip.size() && !skip[i]) {
      skip[i] = 1;
      ++n;
    }
  return n;
}
// the title-command check of an O-N5 sample, judged by the scope each title command is RECORDED into. n5_l.inc N5AtHead
// sees, at a title command's hook, the scope open BEFORE the command (`active`; scope_ok: the command joins it). The
// sample does not fail just because that open scope is not the carrier's: a command that does not join the open scope
// is recorded into a scope of its own (the record loop begins one with the command's own target: a mark the M1 reuse
// did not give the open colour - its depth-only scope -, or the draw after such a mark - its own colour + depth
// target), on the same surfaces with the same views: it writes what V's re-record writes (the B scope's target with the
// command's own RT0 write mask). So such a command (its hook mask holds no hard bit: kTwHard) is PENDING and judged at
// the NEXT hook call - the head hook is moved to its index + 1, so that call is the very next draw, and the open scope
// there is the one the command was recorded into (the record loop assigns active_target only where a scope begins; a
// scope end keeps it) - by N5DTitlePostMask: the attachments the command uses (its own usage: RT0 and / or
// depth-stencil) are the head's surfaces with their own views, and the target's size / samples / reflection / temporal
// flags are the B scope's (d_tt). A hook-time pass needs no post check (the command joins the carrier-equal scope, or -
// a mark the probe admitted - begins its depth-only scope on the same depth view). A command that never reached its
// hook (pass), ran under a diagnostic (diag) or is not the plan's (ptr) fails at once; a pending command with no hook
// call before V (the block's last draw) stays unproven (unobs). The first failure names the skipped sample (the l-skip
// line's why=, the n5d-plan line's dtw[]); dor= post: counts the title commands of the samples V took that were proven
// by their recorded scope.
// drop: a block draw the record loop's drop rule claims live never records (N5DLiveDrop) reached the head hook - live
// recorded it, so the claim is wrong: hard, the sample is skipped (V would leave out a draw live drew).
enum N5DTitleWhy : uint8_t { kTwOk = 0, kTwPass, kTwDiag, kTwPtr, kTwScope, kTwRt0, kTwCsurf, kTwDsurf, kTwCview,
                             kTwDview, kTwRefl, kTwTemp, kTwSize, kTwPost, kTwUnobs, kTwDrop, kTwCount };
inline constexpr const char* kN5DTitleWhyNames[kTwCount] = {"ok",    "pass",  "diag",  "ptr",  "scope", "rt0",
                                                            "csurf", "dsurf", "cview", "dview", "refl",  "temp",
                                                            "size",  "post",  "unobs", "drop"};
static_assert(kTwCount == 16, "N5DAcc::or_dtw");
inline constexpr uint32_t N5TwBit(uint8_t w) { return 1u << w; }
inline constexpr uint32_t kTwHard = N5TwBit(kTwPass) | N5TwBit(kTwDiag) | N5TwBit(kTwPtr) | N5TwBit(kTwDrop);
// The facts of a title command at its hook (n5_l.inc): the scope open before it (`active`) against the B scope's
// target at the head (lo.d_tt). A default N5DTitleHook passes.
struct N5DTitleHook {
  bool diag = false;   // a diagnostic / probe substitution of the draw
  bool ptr = true;     // the very command the plan indexed
  bool scope = true;   // scope_ok: the open scope is the carrier's and the command joins it
  bool rt0 = true;     // the open scope has colour attachment 0
  bool csurf = true;   // ... and it is the head's colour surface
  bool dsurf = true;   // the open scope's depth surface is the head's
  bool cview = true;   // the colour view is the surface's own (the twins copy the surface image)
  bool dview = true;   // the depth view is the surface's own
  bool refl = false;   // a reflection target
  bool temp = false;   // a temporal (TAA) shader target
};
inline uint32_t N5DTitleHookMask(const N5DTitleHook& h) {
  uint32_t m = 0;
  if (h.diag) m |= N5TwBit(kTwDiag);
  if (!h.ptr) m |= N5TwBit(kTwPtr);
  if (!h.scope) m |= N5TwBit(kTwScope);
  if (!h.rt0) m |= N5TwBit(kTwRt0);
  if (!h.csurf) m |= N5TwBit(kTwCsurf);
  if (!h.dsurf) m |= N5TwBit(kTwDsurf);
  if (!h.cview) m |= N5TwBit(kTwCview);
  if (!h.dview) m |= N5TwBit(kTwDview);
  if (h.refl) m |= N5TwBit(kTwRefl);
  if (h.temp) m |= N5TwBit(kTwTemp);
  return m;
}
// The scope a pending title command was recorded into (the open scope at the next hook call) against the B scope's
// target, and what the command uses (GetRenderingTargetUsage: colour attachment 0, a depth / stencil aspect). V
// re-records it with tt = d_tt, the twins' views, the command's own RT0 write mask (0 without RT0): the same writes
// iff every attachment it uses is the head's surface with its own view and the target's other fields are d_tt's.
struct N5DTitlePost {
  bool uses_rt0 = false, uses_ds = false;
  bool rt0 = false, csurf = false, cview = false;  // the recorded scope: attachment 0, the head's surface, its own view
  bool ds = false, dsurf = false, dview = false;   // depth-stencil attached, the head's surface, its own view
  bool refl = true, temp = true, size = true;      // is_reflection / the temporal flags / sizes + samples as d_tt's
};
inline uint32_t N5DTitlePostMask(const N5DTitlePost& p) {
  uint32_t m = 0;
  if (p.uses_rt0) {
    if (!p.rt0) m |= N5TwBit(kTwRt0);
    else if (!p.csurf) m |= N5TwBit(kTwCsurf);
    else if (!p.cview) m |= N5TwBit(kTwCview);
  }
  if (p.uses_ds) {
    if (!p.ds || !p.dsurf) m |= N5TwBit(kTwDsurf);
    else if (!p.dview) m |= N5TwBit(kTwDview);
  }
  if (!p.refl) m |= N5TwBit(kTwRefl);
  if (!p.temp) m |= N5TwBit(kTwTemp);
  if (!p.size) m |= N5TwBit(kTwSize);
  return m;
}
inline uint8_t N5DTitleFirst(uint32_t m) {
  for (uint8_t k = 1; k < kTwCount; ++k)
    if (m >> k & 1u) return k;
  return kTwOk;
}
// One sample's title-command state (LOracle::dt; the host test's record loop model drives the same functions).
struct N5DTitleTrack {
  size_t next = 0;                // the next title command expected (an index into the sample's title list)
  bool bad = false;
  uint32_t pend = kN5NoIndex;     // a title command judged by its recorded scope at the next hook call
  uint32_t pend_mask = 0;         // its hook mask (the log)
  uint32_t post_ok = 0;           // title commands proven by their recorded scope
  uint8_t why = kTwOk;            // the first failure: its reason, command, mask (hook / post)
  uint32_t why_cmd = kN5NoIndex, why_mask = 0;
  uint32_t nbad = 0, any = 0;     // failed title commands, the union of their masks
  size_t dnext = 0;               // the next live-dropped draw expected (an index into the drop list)
  uint32_t drop_ok = 0;           // ... the dropped draws proven: no hook call reached them before a later one / V
  void Bad(uint32_t cmd, uint8_t w, uint32_t mask) {
    if (!bad) {
      why = w;
      why_cmd = cmd;
      why_mask = mask;
    }
    bad = true;
    ++nbad;
    any |= mask | N5TwBit(w);
  }
};
// At the head (the sample armed): `head` is checked by the arm itself (its hook mask is the arm's head checks).
inline void N5DTitleBegin(N5DTitleTrack& t, const std::vector<uint32_t>& title, size_t head) {
  t = N5DTitleTrack{};
  if (!title.empty() && title[0] == head) t.next = 1;
}
inline bool N5DTitlePending(const N5DTitleTrack& t) { return t.pend != kN5NoIndex; }
// At a hook call after a pending command: post = N5DTitlePostMask of the open scope (0: proven).
inline void N5DTitleResolve(N5DTitleTrack& t, uint32_t post) {
  if (t.pend == kN5NoIndex) return;
  if (post)
    t.Bad(t.pend, kTwPost, post);
  else
    ++t.post_ok;
  t.pend = kN5NoIndex;
  t.pend_mask = 0;
}
// At a hook call at command index i: every title command below i never reached its hook (an earlier hook's continue).
inline void N5DTitlePassBy(N5DTitleTrack& t, const std::vector<uint32_t>& title, size_t i) {
  while (t.next < title.size() && title[t.next] < i) {
    t.Bad(title[t.next], kTwPass, N5TwBit(kTwPass));
    ++t.next;
  }
}
inline bool N5DTitleIsNext(const N5DTitleTrack& t, const std::vector<uint32_t>& title, size_t i) {
  return t.next < title.size() && title[t.next] == i;
}
// The title command i at its hook (N5DTitleIsNext): hook = N5DTitleHookMask. A hard bit fails it; any other bit makes
// it pending (at most one: the next hook call - before any later title command's - resolves it).
inline void N5DTitleAt(N5DTitleTrack& t, const std::vector<uint32_t>& title, size_t i, uint32_t hook) {
  if (!N5DTitleIsNext(t, title, i)) return;
  if (hook & kTwHard) {
    t.Bad(uint32_t(i), N5DTitleFirst(hook & kTwHard), hook);
  } else if (hook) {
    t.pend = uint32_t(i);
    t.pend_mask = hook;
  }
  ++t.next;
}
// The command index the head hook must see next (n5_l_head_): the draw after a pending command, else the next title
// command, else none.
inline size_t N5DTitleNextHook(const N5DTitleTrack& t, const std::vector<uint32_t>& title) {
  if (t.pend != kN5NoIndex) return size_t(t.pend) + 1;
  return t.next < title.size() ? size_t(title[t.next]) : SIZE_MAX;
}
// the block's draws the record loop drops (drop: N5DOracleTitleCmds' kind 3, ascending): live records nothing for them,
// V re-records none. The head hook proves the claim: its call index is moved to the next one as for a title command
// (N5DTitleNextHookD), and the record loop calls the hook for every draw that passes the drop rule (the hook sits after
// it) - so a dropped draw is proven when a later hook call or V comes first (drop_ok), and one the hook is called AT
// reached it: live recorded it, the claim is wrong (drop, hard). After N5DTitleBegin.
inline void N5DTitleDropBegin(N5DTitleTrack& t, const std::vector<uint32_t>& drop, size_t head) {
  t.dnext = 0;
  t.drop_ok = 0;
  if (!drop.empty() && drop[0] == head) {
    t.Bad(uint32_t(head), kTwDrop, N5TwBit(kTwDrop));  // (the head hook itself is its call)
    t.dnext = 1;
  }
}
// At a hook call at command index i (after N5DTitleResolve, before N5DTitlePassBy).
inline void N5DTitleDropAt(N5DTitleTrack& t, const std::vector<uint32_t>& drop, size_t i) {
  while (t.dnext < drop.size() && drop[t.dnext] < i) {
    ++t.drop_ok;
    ++t.dnext;
  }
  if (t.dnext < drop.size() && drop[t.dnext] == i) {
    t.Bad(uint32_t(i), kTwDrop, N5TwBit(kTwDrop));
    ++t.dnext;
  }
}
inline size_t N5DTitleNextHookD(const N5DTitleTrack& t, const std::vector<uint32_t>& title,
                                const std::vector<uint32_t>& drop) {
  const size_t h = N5DTitleNextHook(t, title);
  return t.dnext < drop.size() ? std::min<size_t>(h, drop[t.dnext]) : h;
}
// At V (before N5DTitleDone): the dropped draws no hook call reached are proven (V is after the block's tail).
inline void N5DTitleDropDone(N5DTitleTrack& t, const std::vector<uint32_t>& drop) {
  if (t.dnext < drop.size()) t.drop_ok += uint32_t(drop.size() - t.dnext);
  t.dnext = drop.size();
}
// At V: a pending command never observed (unobs) and the title commands never reached (pass) fail; true = every title
// command proven.
inline bool N5DTitleDone(N5DTitleTrack& t, const std::vector<uint32_t>& title) {
  if (t.pend != kN5NoIndex) {
    t.Bad(t.pend, kTwUnobs, t.pend_mask);
    t.pend = kN5NoIndex;
  }
  for (; t.next < title.size(); ++t.next) t.Bad(title[t.next], kTwPass, N5TwBit(kTwPass));
  return !t.bad;
}

// ---- the n5d-plan line's window accumulator (the device's N5Log; the simulator's totals) ----------------------------
inline constexpr uint32_t kN5DHistN = 65;   // per-frame NEAR count, list KiB, tile length: 0..63, 64 = >= 64
inline constexpr uint32_t kN5DCpuBins = 128;  // planner us in 2 us bins, the last open
inline uint32_t N5DHistQ(const uint64_t* h, uint32_t bins, double q) {
  uint64_t total = 0;
  for (uint32_t i = 0; i < bins; ++i) total += h[i];
  if (!total) return 0;
  const double want = q * double(total);
  uint64_t acc = 0;
  for (uint32_t i = 0; i < bins; ++i) {
    acc += h[i];
    if (double(acc) >= want) return i;
  }
  return bins - 1;
}
enum N5DAdm : uint8_t { kDaLod0 = 0, kDaGrad, kDaEager, kDaCount };  // the lazy-fetch admission (judge)
inline constexpr const char* kN5DAdmNames[kDaCount] = {"lod0", "grad", "eager"};
struct N5DAcc {
  uint64_t plans = 0, lamp_frames = 0, live = 0;  // plans; with pairs; with pairs and not refused
  std::array<uint64_t, kDrCount> refused{};
  std::array<uint64_t, kN5DClassCount> n{};
  uint64_t far_off = 0, unpaired = 0;
  std::array<uint64_t, kDlWhyCount> left_why{};
  std::array<uint64_t, kDnWhyCount> near_why{};
  std::array<uint64_t, kN5DConeCount> cone{};
  uint64_t unb_ball = 0, unb_sup = 0;
  std::array<uint64_t, kN5DHistN> near_hist{}, bytes_hist{}, tlen_hist{};
  uint32_t near_max = 0, bytes_max = 0, tlen_max = 0;
  uint64_t lists = 0, tiles = 0, nonempty = 0, t_union = 0, t_left = 0, t_right = 0;
  uint64_t overflow = 0;  // frames with a victim
  std::array<uint64_t, kDvCount> victims{};
  uint64_t or_left0 = 0, or_strict = 0;  // live frames eligible for O-N5 (no LEFT / unpaired; and no NEAR)
  std::array<uint64_t, kN5DCpuBins> cpu_hist{};
  uint64_t cpu_ns = 0, cpu_max_ns = 0, cpu_n = 0;
  uint64_t dcpu_ns = 0, dcpu_max_ns = 0;  // the D block alone
  std::array<uint64_t, kDaCount> adm{};
  double T = kN5DTDefault;
  uint32_t families = kN5DFamilies;
  // (S1) the live arm (N5DRun below; n5_l.inc): the latched mode / ceiling arm (the window's last frame), and its
  // chunks - built (the chunks whose fate was decided: armed + head_ref + ptr + missed; a re-plan of the same frame
  // replaces its chunk uncounted), armed at the head (the pointers checked), done (armed and its last role command
  // reached), abort (armed, the recording stopped before its last role command: its skips stay OUT of the exact sums,
  // abort_skip), and over the DONE chunks: near (the role pairs N5DSkipOf chose), plan_near (the plan's own count of
  // the class, N5DPlan::n - independent of the role selection), set (the role commands armed), skip (the commands the
  // loop top skipped); the heads refused (a diagnostic / probe frame, the head's pointer) or never reached (missed),
  // the
  // loop-top pointer mismatches (a set bit whose command was not the plan's: recorded, counted), N5's trips while the arm
  // was latched. The gate (S1, run_validate --n5d-nearx): skip == set == 2 x near and near == plan_near exactly,
  // skip_mis 0, trip 0. skip_con: the armed role commands that are a plan pair's contribution (N5DSkip::con_n;
  // with skip == set, the skipped ones - the role check, independent of the role selection); the gate per arm (run_validate --n5d-nearx / --n5d-nearc / --n5d-nearm): nearx
  // skip == set == 2 x near, skip_con == near; nearc (ceil:3) skip == set == skip_con == near; nearm (ceil:4)
  // skip == set == near, skip_con 0.
  uint32_t mode = 1, ceil = kN5DCeilOff;
  uint64_t x_built = 0, x_armed = 0, x_done = 0, x_abort = 0, x_abort_skip = 0, x_near = 0, x_plan_near = 0, x_set = 0,
           x_skip = 0, x_head = 0, x_ptr = 0, x_missed = 0, x_skip_mis = 0, x_skip_con = 0, trips = 0;
  // (BAKE pilot, quest/bake/bake_field.h; the "bake:" line of n5.inc, not this line) over the DONE chunks: the baked
  // pairs, their role commands (2 per pair) and those the loop top really skipped (the gate: skip == cmds); the head
  // side (n5_l.inc): field draws recorded, refusals (the frame stays title), draws lost after B was drawn
  uint64_t x_bake_plan = 0, x_bake_cmds = 0, x_bake_skip = 0;
  // (LAMPVOL) over the DONE chunks: the dropped pairs (K1 + K2; x_drop_cut K2's), their role commands and those the loop
  // top really skipped (the device proof: skipped == cmds); over the plans (Add): K1's / K2's pairs and K2's candidates
  uint64_t x_drop_plan = 0, x_drop_cut = 0, x_drop_cmds = 0, x_drop_skip = 0;
  uint64_t drop_vol = 0, drop_cut = 0, cut_cand = 0;
  uint64_t bk_frames = 0, bk_matched = 0, bk_left_frames = 0, bk_left = 0, bk_gate_frames = 0, bk_drawn = 0, bk_lost = 0, bk_only = 0;
  uint64_t bk_sc_mixed = 0;  // frames whose baked pairs had different window scissors (the field draw takes the union)
  // (BAKE city) the resident lamps summed over the bake frames, the frame gain summed, snapshot generations seen
  uint64_t bk_lamps = 0, bk_gens = 0, bk_last_gen = 0;
  double bk_wgain_sum = 0.0;
  std::array<uint64_t, 8> bk_refuse{};
  uint64_t bk_rec_ns = 0;
  // (S2) live B (the "b=" group; zeros off it): the lamp frames planned while B was latched (frames), the B draws
  // recorded (drawn: one per frame - chunks_pf = drawn / frames on the live frames), chunks with no listed lamp (empty:
  // armed, nothing drawn - every FAR lamp off screen or none), the head's draw refusals by reason (refused[]: the frame
  // stays title, nothing skipped), the B lamps drawn, the FAR pairs moved to the title at record time by reason
  // (demote[], N5DDemote), the head's recorder cost (alloc + re-record + stamps, us: avg / p90 / max) and the scissor's
  // share of the eye (sc = its px / the eye's, avg over the draws).
  // replan: the heads whose eye block differed from the walk end's and whose re-plan kept the plan (drawn from the
  // head's eye; a refused re-plan counts refused[view]); scempty: the empty chunks whose listed tiles missed the window
  // scissor (counted in empty too)
  // (S3) quads: the B draws recorded as tile quads (gta4_quest_n5d_quads 1), qinst: their quad instances (the non-empty
  // tiles drawn), qtiles: the eye's tiles of those draws (qinst / qtiles = the share rasterised); diag: the B draws
  // recorded under a diagnostic arm (gta4_quest_n5d_bdiag 1 / 2), dmode: the largest such arm of the window
  uint64_t b_frames = 0, b_drawn = 0, b_empty = 0, b_lamps = 0, b_replan = 0, b_sc_empty = 0;
  uint64_t b_quads = 0, b_qinst = 0, b_qtiles = 0, b_diag = 0;
  // qcut: the quad draws whose B scissor the carrier's coverage cut (N5DCarrierCoverOf: S2 would not have shaded every
  // px of the scissor - the quads follow it); qtie: the quad draws where a tie column / row of the carrier's coverage
  // (an edge on a px centre: the top-left premise decided it) lay inside the B scissor
  uint64_t b_qcut = 0, b_qtie = 0;
  uint32_t b_dmode = 0;
  // O-N5 on live B: oracle = the lamp frames whose D chunk O-N5 sampled at its head (the whole block drawn by the title
  // into the real images, B + the title pairs again into the twins at V: no B draw, no skip - counted apart from built
  // / drawn / empty, so the live gates are over the other frames); the "dor=" group: armed (the samples whose twins
  // were seeded: V due), v (V recorded B + the title pairs into the twins and the compare), title (the title commands V
  // re-recorded, summed), skip[] (N5DOrSkip: the head's or V's reason a sample was not taken / dropped)
  uint64_t b_oracle = 0;
  uint64_t or_armed = 0, or_v = 0, or_title = 0;
  std::array<uint64_t, kDoCount> or_skip{};
  // the title skips by their first failure (N5DTitleWhy; dtw[], "ok" not printed: a title skip with no title
  // failure - no carrier / no live B - counts there) and the title commands proven by their recorded scope on the
  // samples V took (dor= post)
  uint64_t or_tpost = 0;
  std::array<uint64_t, kTwCount> or_dtw{};
  // the block draws the record loop drops (N5DLiveDrop: not recorded by live, not re-recorded by V), proven on the
  // samples V took (dor= ldrop) and those samples (ldsam)
  uint64_t or_ldrop = 0, or_ldsam = 0;
  std::array<uint64_t, kDbCount - 1> b_refuse{};  // (every reason but ok)
  std::array<uint64_t, 6> b_demote{};   // (kDdCount)
  std::array<uint64_t, kN5DCpuBins> b_rec_hist{};
  uint64_t b_rec_ns = 0, b_rec_max_ns = 0, b_rec_n = 0;
  double b_sc_share = 0.0;
  void AddRec(uint64_t ns) {
    ++b_rec_n;
    b_rec_ns += ns;
    b_rec_max_ns = std::max(b_rec_max_ns, ns);
    ++b_rec_hist[std::min<uint64_t>(ns / 2000u, kN5DCpuBins - 1)];
  }
  // ns: the frame's planner cost on the recorder (N5PlanFrame's scan + the D block: cpu_us, the gate's p90); d_ns: the
  // D block alone (dcpu_us)
  void AddCpu(uint64_t ns, uint64_t d_ns) {
    ++cpu_n;
    cpu_ns += ns;
    cpu_max_ns = std::max(cpu_max_ns, ns);
    ++cpu_hist[std::min<uint64_t>(ns / 2000u, kN5DCpuBins - 1)];
    dcpu_ns += d_ns;
    dcpu_max_ns = std::max(dcpu_max_ns, d_ns);
  }
  // (n5res) the XL layout class (the "n5d-xl" line, XlText; printed only while gta4_quest_n5d_xl != 0): the lamp
  // frames whose list was XL / v2 / refused for its tiles, the XL pool's peak and pool victims, the last frame's grid
  // and limit; the head's XL draws and its module / quad refusals of XL lists (n5_l.inc).
  uint64_t xl_frames = 0, xl_v2_frames = 0, xl_cap_refused = 0, xl_victims_pool = 0;
  uint32_t xl_pool_max = 0, xl_w = 0, xl_h = 0, xl_tx = 0, xl_ty = 0, xl_cap = 0;
  uint64_t xl_drawn = 0, xl_mod_refuse = 0, xl_quad_refuse = 0;
  // O-N5 on the XL class: the D samples V recorded (dor= v) by their list's class (n5_list.h N5DXlCoverOf at V) - v2 /
  // XL, and of the XL ones those with a non-empty tile past 2116 (hi), in the last column or row (edge), on a partial
  // edge tile (part) and with overflow victims (vic). The n5d-xl line's or= group (printed only while gta4_quest_n5d_xl
  // != 0, as the line itself)
  uint64_t or_xl_v2 = 0, or_xl = 0, or_xl_hi = 0, or_xl_edge = 0, or_xl_part = 0, or_xl_vic = 0;
  void AddOrXl(const N5DXlCov& c) {
    if (!c.valid) return;
    if (!c.xl) {
      ++or_xl_v2;
      return;
    }
    ++or_xl;
    if (c.hi) ++or_xl_hi;
    if (c.edge_r || c.edge_b) ++or_xl_edge;
    if (c.part) ++or_xl_part;
    if (c.vic) ++or_xl_vic;
  }
  void Add(const N5DPlan& p, const N5DIn& in) {
    ++plans;
    T = in.T;
    families = in.families;
    if (p.pair.empty()) return;
    ++lamp_frames;
    xl_cap = in.list.max_tiles;
    xl_w = in.view.width;
    xl_h = in.view.height;
    xl_tx = p.list.tiles_x;
    xl_ty = p.list.tiles_y;
    if (p.list.why == kDlwTiles) {
      ++xl_cap_refused;
    } else if (p.list.lay.xl) {
      ++xl_frames;
      xl_victims_pool += p.list.victim_why[kDvPool];
      xl_pool_max = std::max(xl_pool_max, uint32_t(p.list.pool.size()));
    } else {
      ++xl_v2_frames;
    }
    ++refused[p.refuse];
    drop_vol += p.n_drop;
    drop_cut += p.n_cut;
    cut_cand += p.cut_cand;
    for (uint32_t c = 0; c < kN5DClassCount; ++c) n[c] += p.n[c];
    far_off += p.far_off;
    unpaired += p.facts.unpaired;
    for (uint32_t i = 0; i < kDlWhyCount; ++i) left_why[i] += p.left_why[i];
    for (uint32_t i = 0; i < kDnWhyCount; ++i) near_why[i] += p.near_why[i];
    for (uint32_t i = 0; i < kN5DConeCount; ++i) cone[i] += p.cone[i];
    unb_ball += p.unb_ball;
    unb_sup += p.unb_sup;
    near_max = std::max(near_max, p.n[kN5DNear]);
    ++near_hist[std::min<uint32_t>(p.n[kN5DNear], kN5DHistN - 1)];
    if (p.list.why == kDlwOk && !p.list.entry.empty()) {
      ++lists;
      tiles += p.list.entry.size();
      nonempty += p.list.nonempty;
      t_union += p.list.tiles_union;
      t_left += p.list.tiles_left;
      t_right += p.list.tiles_right;
      const uint32_t kib = (p.list.bytes + 1023u) / 1024u;
      ++bytes_hist[std::min<uint32_t>(kib, kN5DHistN - 1)];
      bytes_max = std::max(bytes_max, p.list.bytes);
      for (uint32_t e : p.list.entry) {
        const uint32_t c = N5DEntryCount(e);
        if (!c) continue;
        ++tlen_hist[std::min<uint32_t>(c, kN5DHistN - 1)];
        tlen_max = std::max(tlen_max, c);
      }
    }
    if (!p.list.victims.empty()) ++overflow;
    for (uint32_t i = 0; i < kDvCount; ++i) victims[i] += p.list.victim_why[i];
    if (p.refuse == kDrOk) {
      ++live;
      or_left0 += p.or_left0 ? 1u : 0u;
      or_strict += p.or_strict ? 1u : 0u;
    }
  }
  // "n5d-plan frames= lamp_frames= live= refused[..]= T= fam= lamps_pf= far_pf= near_pf= left_pf= far_off_pf=
  //  unpaired_pf= left[..]= near[..]= near_n=p50:,p90:,max: unb=ball:,sup: cone[..]= cov= infl= list_b=p50:,p99:,max:
  //  tile_len=p50:,p99:,max: overflow=frames:,lamps:,tile:,pool: or=left0:,strict: cpu_us=avg:,p50:,p90:,max:
  //  dcpu_us=avg:,max: adm=lod0:,grad:,eager: d=mode:,ceil: nearx=... skip_cmds_pf= trip=" (S1 / S1.R: see the fields
  //  above) (cpu_us: N5PlanFrame's scan + the D block per D frame; dcpu_us: the block) (per frame: over lamp_frames;
  //  cov = non-empty tiles / tiles of the lists; infl = 2 x the union's lamp-tiles / (left + right) - 1; list_b in
  //  bytes from 1 KiB bins (the bin's upper edge); or: share of live)
  std::string Text() const {
    const double lf = lamp_frames ? double(lamp_frames) : 1.0;
    const auto pf = [&](uint64_t v) { return double(v) / lf; };
    const auto join = [](const auto& a, size_t k) {
      std::string s;
      for (size_t i = 0; i < k; ++i) s += (i ? "," : "") + std::to_string(a[i]);
      return s;
    };
    const auto names = [](const char* const* nm, size_t k) {
      std::string s;
      for (size_t i = 0; i < k; ++i) s += (i ? "," : "") + std::string(nm[i]);
      return s;
    };
    const double tot = double(n[0] + n[1] + n[2]);
    char b[1024];
    std::snprintf(b, sizeof(b),
                  "n5d-plan frames=%llu lamp_frames=%llu live=%llu refused[%s]=%s T=%.4g fam=%#x lamps_pf=%.2f "
                  "far_pf=%.2f near_pf=%.2f left_pf=%.2f far_off_pf=%.2f unpaired_pf=%.2f",
                  (unsigned long long)plans, (unsigned long long)lamp_frames, (unsigned long long)live,
                  names(kN5DRefuseNames + 1, kDrCount - 1).c_str(), join(&refused[1], kDrCount - 1).c_str(), T,
                  families, tot / lf, pf(n[kN5DFar]), pf(n[kN5DNear]), pf(n[kN5DLeft]), pf(far_off), pf(unpaired));
    std::string s = b;
    s += " left[" + names(kN5DLeftNames, kDlWhyCount) + "]=" + join(left_why, kDlWhyCount);
    s += " near[" + names(kN5DNearNames, kDnWhyCount) + "]=" + join(near_why, kDnWhyCount);
    std::snprintf(b, sizeof(b), " near_n=p50:%u,p90:%u,max:%u unb=ball:%llu,sup:%llu",
                  N5DHistQ(near_hist.data(), kN5DHistN, 0.5), N5DHistQ(near_hist.data(), kN5DHistN, 0.9), near_max,
                  (unsigned long long)unb_ball, (unsigned long long)unb_sup);
    s += b;
    s += " cone[" + names(kN5DConeNames, kN5DConeCount) + "]=" + join(cone, kN5DConeCount);
    const double infl = t_left + t_right ? 2.0 * double(t_union) / double(t_left + t_right) - 1.0 : 0.0;
    const uint32_t b50 = N5DHistQ(bytes_hist.data(), kN5DHistN, 0.5), b99 = N5DHistQ(bytes_hist.data(), kN5DHistN, 0.99);
    std::snprintf(b, sizeof(b),
                  " cov=%.4f infl=%.4f lists=%llu list_b=p50:%u,p99:%u,max:%u tile_len=p50:%u,p99:%u,max:%u "
                  "overflow=frames:%llu,lamps:%llu,tile:%llu,pool:%llu or=left0:%.4f,strict:%.4f "
                  "cpu_us=avg:%.1f,p50:%u,p90:%u,max:%.1f dcpu_us=avg:%.1f,max:%.1f adm=lod0:%llu,grad:%llu,eager:%llu",
                  tiles ? double(nonempty) / double(tiles) : 0.0, infl, (unsigned long long)lists, b50 * 1024u,
                  b99 * 1024u, bytes_max, N5DHistQ(tlen_hist.data(), kN5DHistN, 0.5),
                  N5DHistQ(tlen_hist.data(), kN5DHistN, 0.99), tlen_max, (unsigned long long)overflow,
                  (unsigned long long)victims[kDvLamps], (unsigned long long)victims[kDvTile],
                  (unsigned long long)victims[kDvPool], live ? double(or_left0) / double(live) : 0.0,
                  live ? double(or_strict) / double(live) : 0.0,
                  cpu_n ? double(cpu_ns) / double(cpu_n) / 1000.0 : 0.0,
                  cpu_n ? 2u * (N5DHistQ(cpu_hist.data(), kN5DCpuBins, 0.5) + 1u) : 0u,
                  cpu_n ? 2u * (N5DHistQ(cpu_hist.data(), kN5DCpuBins, 0.9) + 1u) : 0u, double(cpu_max_ns) / 1000.0,
                  cpu_n ? double(dcpu_ns) / double(cpu_n) / 1000.0 : 0.0, double(dcpu_max_ns) / 1000.0,
                  (unsigned long long)adm[kDaLod0], (unsigned long long)adm[kDaGrad], (unsigned long long)adm[kDaEager]);
    s += b;
    // " d=mode:,ceil: nearx=built:,armed:,done:,abort:,abort_skip:,near:,
    // plan_near:,set:,skip:,head_ref:,ptr:,missed:,skip_mis:,skip_con: skip_cmds_pf= trip=" (skip_cmds_pf over
    // lamp_frames, as near_pf; the exact gate is over the done chunks; the field group keeps its S1 name for every arm)
    std::snprintf(b, sizeof(b),
                  " d=mode:%u,ceil:%u nearx=built:%llu,armed:%llu,done:%llu,abort:%llu,abort_skip:%llu,near:%llu,"
                  "plan_near:%llu,set:%llu,skip:%llu,head_ref:%llu,ptr:%llu,missed:%llu,skip_mis:%llu,skip_con:%llu "
                  "skip_cmds_pf=%.3f trip=%llu",
                  mode, ceil, (unsigned long long)x_built, (unsigned long long)x_armed, (unsigned long long)x_done,
                  (unsigned long long)x_abort, (unsigned long long)x_abort_skip, (unsigned long long)x_near,
                  (unsigned long long)x_plan_near, (unsigned long long)x_set, (unsigned long long)x_skip,
                  (unsigned long long)x_head, (unsigned long long)x_ptr, (unsigned long long)x_missed,
                  (unsigned long long)x_skip_mis, (unsigned long long)x_skip_con, pf(x_skip),
                  (unsigned long long)trips);
    s += b;
    // " b=frames:,drawn:,empty:,lamps:,replan:,scempty:
    // refused[scope,view,carrier,adm,module,alloc,rec,sc,list,stencil]=.. demote[stagemap,views,banks,consts,raster,
    // scissor]=.. rec_us=avg:,p90:,max: sc=" (always printed; zeros off B). rec_us: the walk end's B block (admission,
    // relist, pack, scissor) + the head (re-plan, alloc, re-record, stamps), per B draw (S3) +
    // ",quads:,qinst:,qtiles:,diag:,dmode:" (zeros off the quads / the diagnostic arms);
    // + ",qcut:,qtie:"
    std::snprintf(b, sizeof(b),
                  " b=frames:%llu,drawn:%llu,empty:%llu,lamps:%llu,replan:%llu,scempty:%llu,quads:%llu,qinst:%llu,"
                  "qtiles:%llu,diag:%llu,dmode:%u,qcut:%llu,qtie:%llu,oracle:%llu",
                  (unsigned long long)b_frames, (unsigned long long)b_drawn, (unsigned long long)b_empty,
                  (unsigned long long)b_lamps, (unsigned long long)b_replan, (unsigned long long)b_sc_empty,
                  (unsigned long long)b_quads, (unsigned long long)b_qinst, (unsigned long long)b_qtiles,
                  (unsigned long long)b_diag, b_dmode, (unsigned long long)b_qcut, (unsigned long long)b_qtie,
                  (unsigned long long)b_oracle);
    s += b;
    s += " refused[" + names(kN5DBWhyNamesP, b_refuse.size()) + "]=" + join(b_refuse, b_refuse.size());
    s += " demote[" + names(kN5DDemoteNamesP, b_demote.size()) + "]=" + join(b_demote, b_demote.size());
    std::snprintf(b, sizeof(b), " rec_us=avg:%.1f,p90:%u,max:%.1f sc=%.4f",
                  b_rec_n ? double(b_rec_ns) / double(b_rec_n) / 1000.0 : 0.0,
                  b_rec_n ? 2u * (N5DHistQ(b_rec_hist.data(), kN5DCpuBins, 0.9) + 1u) : 0u,
                  double(b_rec_max_ns) / 1000.0, b_drawn ? b_sc_share / double(b_drawn) : 0.0);
    s += b;
    // O-N5 on live B: " dor=armed:,v:,title:,post:,ldrop:,ldsam: dskip[diag,..]=.. dtw[pass,..]=.." (zeros without
    // the oracle; post: and dtw[], ldrop: / ldsam: and dtw[] drop)
    std::snprintf(b, sizeof(b), " dor=armed:%llu,v:%llu,title:%llu,post:%llu,ldrop:%llu,ldsam:%llu",
                  (unsigned long long)or_armed, (unsigned long long)or_v, (unsigned long long)or_title,
                  (unsigned long long)or_tpost, (unsigned long long)or_ldrop, (unsigned long long)or_ldsam);
    s += b;
    s += " dskip[" + names(kN5DOrSkipNames, or_skip.size()) + "]=" + join(or_skip, or_skip.size());
    s += " dtw[" + names(kN5DTitleWhyNames + 1, kTwCount - 1) + "]=" + join(&or_dtw[1], kTwCount - 1);
    // (LAMPVOL) " drop=pairs:,cmds:,skipped:,vol:,cut: cut=pairs:,plan:,cand:" - drop over the done chunks (the proof:
    // skipped == cmds == 2 x pairs), vol / cut the plans' K1 / K2 pairs (live B or not); cut=pairs: the done chunks'
    // K2 pairs, plan: the plans', cand: K2's candidates (all zeros with the lever off)
    std::snprintf(b, sizeof(b), " drop=pairs:%llu,cmds:%llu,skipped:%llu,vol:%llu,cut:%llu cut=pairs:%llu,plan:%llu,cand:%llu",
                  (unsigned long long)x_drop_plan, (unsigned long long)x_drop_cmds, (unsigned long long)x_drop_skip,
                  (unsigned long long)drop_vol, (unsigned long long)drop_cut, (unsigned long long)x_drop_cut,
                  (unsigned long long)drop_cut, (unsigned long long)cut_cand);
    s += b;
    return s;
  }
  // "n5d-xl cvar= cap= eye=WxH grid=TXxTY class= frames= v2_frames= cap_refused= pool=max:N/CAP victims_pool=
  //  b=drawn:,mod_refuse:,quad_refuse: module=" - the engagement proof of the XL class
  std::string XlText(uint32_t cvar, const char* module) const {
    char b[512];
    const bool xl = xl_tx * xl_ty > kN5DMaxTilesV2;
    std::snprintf(b, sizeof(b),
                  "n5d-xl cvar=%u cap=%u eye=%ux%u grid=%ux%u class=%s frames=%llu v2_frames=%llu cap_refused=%llu "
                  "pool=max:%u/%u victims_pool=%llu b=drawn:%llu,mod_refuse:%llu,quad_refuse:%llu module=%s",
                  cvar, xl_cap, xl_w, xl_h, xl_tx, xl_ty, xl ? "xl" : "v2", (unsigned long long)xl_frames,
                  (unsigned long long)xl_v2_frames, (unsigned long long)xl_cap_refused, xl_pool_max,
                  xl ? kN5DPoolCapXl : kN5DPoolCap, (unsigned long long)xl_victims_pool,
                  (unsigned long long)xl_drawn, (unsigned long long)xl_mod_refuse,
                  (unsigned long long)xl_quad_refuse, module ? module : "none");
    // " or=v2:,xl:,hi:,edge:,part:,vic:" - O-N5's D samples by class (zeros off the oracle)
    std::string s = b;
    std::snprintf(b, sizeof(b), " or=v2:%llu,xl:%llu,hi:%llu,edge:%llu,part:%llu,vic:%llu",
                  (unsigned long long)or_xl_v2, (unsigned long long)or_xl, (unsigned long long)or_xl_hi,
                  (unsigned long long)or_xl_edge, (unsigned long long)or_xl_part, (unsigned long long)or_xl_vic);
    return s + b;
  }
};

// ---- the record loop's side of D's chunk: ONE code for the renderer and the host test ----------
// The renderer (n5_l.inc: N5LBuildChunks builds, N5AtCommand runs the loop top) and n5d_test's record loop call these
// same functions, so the arm / skip / count logic the host test checks is the device's. The chunk's life: built
// (N5DRunBuild: wait) -> at its head's loop top (N5DRunAtTop: armed - pend - or refused head_ref / ptr / missed) ->
// each loop-top call after the skip decision (N5DRunAfter: the frame's skips; the chunk is DONE once the loop reaches its
// last role command, and only then its counts join the window's exact sums) -> retired by the next build (N5DRunRetire:
// a chunk still waiting is missed, an armed one never done is an abort - the recording stopped inside the block).
struct N5DRun {
  N5DSkip skip;            // the chunk (N5DSkipOf)
  uint32_t frame = 0;      // the frame it was built for (a re-plan of the same frame replaces it uncounted)
  uint32_t plan_n = 0;     // the plan's own count of the skipped classes (N5DPlan::n): plan_near
  uint32_t set = 0;        // the role commands armed (N5DArmSkip)
  uint32_t skipped = 0;    // the commands skipped so far this frame
  bool wait = false;       // built, its head not reached yet
  bool pend = false;       // armed, its last role command not reached yet
  bool b = false;          // (S2) live B: armed at the head's HEAD HOOK (N5DRunAtHead: the B draw first), not at its
                           // loop top (N5DRunAtTop leaves the head itself to the hook)
  // (BAKE pilot) the role commands of the plan's baked pairs (sorted) and how many of them the loop top really skipped
  std::vector<uint32_t> baked_cmds;
  uint32_t plan_baked = 0, skipped_baked = 0;
  // (LAMPVOL) the role commands of the plan's dropped pairs (K1 + K2; sorted; only when the chunk skips the FAR class)
  // and how many of them the loop top really skipped; plan_cut: of those pairs, K2's
  std::vector<uint32_t> drop_cmds;
  uint32_t plan_drop = 0, plan_cut = 0, skipped_drop = 0;
};
// The skip decision of the loop top (L's chunks and D's): 0 recorded, 1 skipped, 2 the bit is set but the command is
// not the very one the plan indexed (recorded; L counts l_skip_mismatch, D skip_mis). ptr_ok() is asked only for a set bit.
template <class PtrOk>
inline int N5SkipAt(size_t ci, size_t until, const std::vector<uint8_t>& bits, PtrOk&& ptr_ok) {
  if (ci > until || ci >= bits.size() || !bits[ci]) return 0;
  return ptr_ok() ? 1 : 2;
}
// A chunk not done is retired: still waiting -> missed (built: its fate decided); armed, not done -> abort.
inline void N5DRunRetire(N5DRun& r, N5DAcc& a) {
  if (r.wait) {
    ++a.x_built;
    ++a.x_missed;
  }
  if (r.pend) {
    ++a.x_abort;
    a.x_abort_skip += r.skipped;
  }
  r.wait = r.pend = false;
}
// The frame's build (the renderer: N5LBuildChunks in D mode, the bitset already cleared): the previous chunk retired
// (the same frame's chunk still waiting - a TextureLock re-plan - is replaced uncounted), then this frame's chunk from
// its plan. cls_mask: the skipped classes (N5DCeilClasses of the arm: nearx = NEAR; S2's B = FAR); roles: the skipped
// commands of each such pair (N5DCeilRoles: nearx both, nearc the contributions, nearm the marks). false: no chunk (a
// refused plan, no role, or its block past the frame's commands).
inline bool N5DRunBuild(N5DRun& r, N5DAcc& a, const N5DPlan& p, const std::vector<N5Pair>& pairs, uint32_t cls_mask,
                        uint32_t roles, size_t n_cmds, uint32_t frame, uint32_t mut = 0, bool b = false) {
  if (r.wait && r.frame == frame) r.wait = false;  // (a re-plan of the frame: the chunk replaced)
  N5DRunRetire(r, a);
  r.b = b;
  const uint32_t mask = cls_mask;
  r.baked_cmds.clear();
  r.plan_baked = r.skipped_baked = 0;
  r.drop_cmds.clear();
  r.plan_drop = r.plan_cut = r.skipped_drop = 0;
  if (!N5DSkipOf(p, pairs, mask, roles, r.skip, mut) || r.skip.tail >= n_cmds) return false;
  if ((p.n_drop || p.n_cut) && (mask >> kN5DFar & 1u)) [[unlikely]] {
    for (size_t k = 0; k < pairs.size() && k < p.pair.size(); ++k)
      if (p.pair[k].dropped && p.pair[k].cls == kN5DFar) {
        if (roles & kN5DRoleMark) r.drop_cmds.push_back(pairs[k].mark);
        if (roles & kN5DRoleContrib) r.drop_cmds.push_back(pairs[k].contrib);
        ++r.plan_drop;
        if (p.pair[k].cut) ++r.plan_cut;
      }
    std::sort(r.drop_cmds.begin(), r.drop_cmds.end());
  }
  if (p.n_baked) {
    for (size_t k = 0; k < pairs.size() && k < p.pair.size(); ++k)
      if (p.pair[k].baked) {
        r.baked_cmds.push_back(pairs[k].mark);
        r.baked_cmds.push_back(pairs[k].contrib);
      }
    std::sort(r.baked_cmds.begin(), r.baked_cmds.end());
    r.plan_baked = p.n_baked;
  }
  r.plan_n = 0;
  for (uint32_t c = 0; c < kN5DClassCount; ++c)
    if (mask >> c & 1u) r.plan_n += p.n[c];
  r.frame = frame;
  r.set = r.skipped = 0;
  r.wait = true;
  return true;
}
enum N5DArmAt : uint8_t { kDtNone = 0, kDtArmed, kDtMissed, kDtHead, kDtPtr, kDtDraw };
// The loop top while the chunk waits (the renderer calls it for command_index >= its head): decided ONCE, before
// anything is skipped. The loop's first call past the head (an earlier hook's `continue` passed it): missed. head_ok():
// the head is the plan's command on a frame that is no diagnostic / probe frame; planned(i): command i is the very
// command the plan indexed - every role command checked. Armed: the bits set, until = the last role command.
template <class HeadOk, class Planned>
inline N5DArmAt N5DRunAtTop(N5DRun& r, N5DAcc& a, size_t ci, HeadOk&& head_ok, Planned&& planned,
                            std::vector<uint8_t>& bits, size_t& until) {
  if (!r.wait || ci < r.skip.head || (r.b && ci == r.skip.head)) return kDtNone;  // (S2: B's head is the hook's)
  r.wait = false;
  ++a.x_built;
  if (ci != r.skip.head) {
    ++a.x_missed;
    return kDtMissed;
  }
  if (!head_ok()) {
    ++a.x_head;
    return kDtHead;
  }
  for (uint32_t i : r.skip.cmds)
    if (!planned(i)) {
      ++a.x_ptr;
      return kDtPtr;
    }
  r.set = N5DArmSkip(r.skip, bits);
  until = r.skip.until;
  r.pend = true;
  ++a.x_armed;
  return kDtArmed;
}
// (S2) live B's chunk at its head's HEAD HOOK (n5_l.inc N5AtHead; the loop top passed the head by, N5DRun::b), decided
// ONCE as N5DRunAtTop: head_ok(), then every role command's pointer, and only then draw() records the B draw (kDbOk =
// drawn or nothing to draw - an empty list -; else the refusal: nothing was recorded, the frame stays title,
// a.b_refuse[why]). A drawn chunk arms its bits; the caller then skips the head mark itself when its bit is set (a FAR
// head: N5SkipAt at the head, then N5DRunAfter). A head the hook never reaches stays waiting: the next loop top past it
// (N5DRunAtTop) or the next build counts it missed.
template <class HeadOk, class Planned, class Draw>
inline N5DArmAt N5DRunAtHead(N5DRun& r, N5DAcc& a, size_t ci, HeadOk&& head_ok, Planned&& planned, Draw&& draw,
                             std::vector<uint8_t>& bits, size_t& until) {
  if (!r.wait || !r.b || ci != r.skip.head) return kDtNone;
  r.wait = false;
  ++a.x_built;
  if (!head_ok()) {
    ++a.x_head;
    return kDtHead;
  }
  for (uint32_t i : r.skip.cmds)
    if (!planned(i)) {
      ++a.x_ptr;
      return kDtPtr;
    }
  const uint8_t why = draw();
  if (why != kDbOk) {
    ++a.b_refuse[std::min<size_t>(why, a.b_refuse.size()) - 1u];
    return kDtDraw;
  }
  r.set = N5DArmSkip(r.skip, bits);
  until = r.skip.until;
  r.pend = true;
  ++a.x_armed;
  return kDtArmed;
}
// After the loop top's skip decision for command ci (sk: N5SkipAt's result), while the chunk is armed: the frame's
// skips; at its last role command (ci >= until; a chunk with no role pair: at its head) the chunk is done and its counts
// join the window's exact sums.
inline void N5DRunAfter(N5DRun& r, N5DAcc& a, size_t ci, int sk) {
  if (!r.pend) return;
  if (sk == 1) {
    ++r.skipped;
    if (!r.baked_cmds.empty() && std::binary_search(r.baked_cmds.begin(), r.baked_cmds.end(), uint32_t(ci)))
      ++r.skipped_baked;
    if (!r.drop_cmds.empty() && std::binary_search(r.drop_cmds.begin(), r.drop_cmds.end(), uint32_t(ci)))
      ++r.skipped_drop;
  } else if (sk == 2) {
    ++a.x_skip_mis;
  }
  if (ci < r.skip.until) return;
  r.pend = false;
  ++a.x_done;
  a.x_near += r.skip.lamps;
  a.x_plan_near += r.plan_n;
  a.x_set += r.set;
  a.x_skip += r.skipped;
  a.x_skip_con += r.skip.con_n;  // (the role check, N5DSkip::con_n)
  a.x_bake_plan += r.plan_baked;    // (BAKE pilot: the done chunks' baked pairs and their role commands really skipped)
  a.x_bake_skip += r.skipped_baked;
  a.x_bake_cmds += r.baked_cmds.size();
  a.x_drop_plan += r.plan_drop;  // (LAMPVOL: the done chunks' dropped pairs and their role commands really skipped)
  a.x_drop_cut += r.plan_cut;
  a.x_drop_cmds += r.drop_cmds.size();
  a.x_drop_skip += r.skipped_drop;
}

// ---- the lamp dump (gta4_quest_n5_dump N; "n5 lamp-dump" lines; the simulator's input) ------------------------------
// Floats as their IEEE bits (8 hex digits each, comma separated): the simulator rebuilds the device's inputs bit for
// bit. One frame line:
//   n5 lamp-dump f=<frame> kind=frame pairs=<n> fok= cok= vok= foreign= unpaired= head= tail= view=<vx,vy,vw,vh,hx,hy,
//   zmin,zmax,o0,o1,w_near (bits)> dim=<width>,<height>,<neg11>,<right> ps=<PS c12,c15,c208,c209 (16 bits)> T=<%.17g>
//   fam=<hex> cone=<0|1> victims=<0|1> bins=<0|1> refuse=<name> cls=<F|N|L per pair, title order>
// and one line per pair (title order, k = 0..pairs-1):
//   n5 lamp-dump f=<frame> kind=pair k=<k> cmd=<mark>/<contribution> fam=<family> vs=<mark>/<con> st=<state>
//   clip=<clip class> regs=<0|1> c=<contribution VS c208..c219 (48 bits)> mvp=<mark VS c8..c11 (16)>
//   m208=<mark VS c208..c213 (24)> cls=<F|N|L> why=<reason>
inline std::string N5DHex(const float* v, size_t n) {
  std::string s;
  s.reserve(n * 9);
  char b[16];
  for (size_t i = 0; i < n; ++i) {
    uint32_t u;
    std::memcpy(&u, v + i, 4);
    std::snprintf(b, sizeof(b), i ? ",%08x" : "%08x", u);
    s += b;
  }
  return s;
}
inline bool N5DParseHex(const std::string& s, float* out, size_t n) {
  size_t i = 0, k = 0;
  while (k < n) {
    if (i + 8 > s.size()) return false;
    uint32_t u = 0;
    for (size_t j = 0; j < 8; ++j) {
      const char ch = s[i + j];
      const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                    : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
      if (d < 0) return false;
      u = u << 4 | uint32_t(d);
    }
    std::memcpy(out + k, &u, 4);
    ++k;
    i += 8;
    if (k < n) {
      if (i >= s.size() || s[i] != ',') return false;
      ++i;
    }
  }
  return i == s.size();
}
// The value of " key=" in a line (up to the next space); "" when absent.
inline std::string N5DField(const std::string& line, const char* key) {
  const std::string k = std::string(" ") + key + "=";
  const size_t p = line.find(k);
  if (p == std::string::npos) return std::string();
  const size_t b = p + k.size();
  const size_t e = line.find(' ', b);
  return line.substr(b, e == std::string::npos ? std::string::npos : e - b);
}
// "a<sep>b<sep>..." -> n unsigned decimals (false: a missing / malformed field or trailing text).
inline bool N5DParseU32s(const std::string& s, char sep, uint32_t* out, size_t n) {
  size_t i = 0;
  for (size_t k = 0; k < n; ++k) {
    if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
    uint64_t v = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') v = v * 10u + uint64_t(s[i++] - '0');
    if (v > 0xFFFFFFFFull) return false;
    out[k] = uint32_t(v);
    if (k + 1 < n) {
      if (i >= s.size() || s[i] != sep) return false;
      ++i;
    }
  }
  return i == s.size();
}
inline std::string N5DDumpFrameText(uint32_t frame, const N5DFrameFacts& f, const N5DIn& in, const N5DPlan& p) {
  const N5View& v = in.view;
  const float vf[11] = {v.vx, v.vy, v.vw, v.vh, v.hx, v.hy, v.zmin, v.zmax, v.o[0], v.o[1], v.w_near};
  float ps[16];
  std::memcpy(ps, in.list.ps_c12, 16);
  std::memcpy(ps + 4, in.list.ps_c15, 16);
  std::memcpy(ps + 8, in.list.ps_c208, 16);
  std::memcpy(ps + 12, in.list.ps_c209, 16);
  char b[512];
  std::snprintf(b, sizeof(b),
                "n5 lamp-dump f=%u kind=frame pairs=%u fok=%d cok=%d vok=%d foreign=%u unpaired=%u head=%d tail=%d "
                "dim=%u,%u,%d,%d T=%.17g fam=%#x cone=%d victims=%d bins=%d refuse=%s",
                frame, uint32_t(p.pair.size()), f.frame_ok ? 1 : 0, f.carrier_ok ? 1 : 0, f.view_ok ? 1 : 0,
                f.foreign, f.unpaired, f.head == kN5NoIndex ? -1 : int32_t(f.head),
                f.tail == kN5NoIndex ? -1 : int32_t(f.tail), v.width, v.height, v.neg11 ? 1 : 0, v.right ? 1 : 0, in.T,
                in.families, in.cone ? 1 : 0, in.list.victims ? 1 : 0, in.list.bins ? 1 : 0,
                kN5DRefuseNames[p.refuse < kDrCount ? p.refuse : 0]);
  // the tile limit only when it is not today's 2116 (gta4_quest_n5d_xl 0: the dump line byte for byte as before)
  const std::string xt =
      in.list.max_tiles != kN5DMaxTilesV2 ? " xt=" + std::to_string(in.list.max_tiles) : std::string();
  return std::string(b) + " view=" + N5DHex(vf, 11) + " ps=" + N5DHex(ps, 16) + " cls=" + p.ClassString() + xt;
}
// The reason name of a pair's class (the pair line's why=; the simulator compares it).
inline const char* N5DWhyName(const N5DPairOut& o) {
  return o.cls == kN5DLeft ? (o.why < kDlWhyCount ? kN5DLeftNames[o.why] : "?")
         : o.cls == kN5DNear ? (o.why < kDnWhyCount ? kN5DNearNames[o.why] : "?")
                             : "far";
}
inline std::string N5DDumpPairText(uint32_t frame, uint32_t k, const N5Pair& pr, const N5DLampIn& l,
                                   const float m208[24], const N5DPairOut& o) {
  char b[256];
  const char* why = N5DWhyName(o);
  std::snprintf(b, sizeof(b), "n5 lamp-dump f=%u kind=pair k=%u cmd=%u/%u fam=%u vs=%u/%u st=%u clip=%u regs=%d",
                frame, k, pr.mark, pr.contrib, unsigned(pr.family), unsigned(pr.mark_vs), unsigned(pr.contrib_vs),
                unsigned(pr.state), unsigned(pr.clip), l.regs ? 1 : 0);
  return std::string(b) + " c=" + N5DHex(&l.src.vs[0][0], 48) + " mvp=" + N5DHex(l.src.mark_vp, 16) +
         " m208=" + N5DHex(m208, 24) + " cls=" + std::string(1, o.cls < kN5DClassCount ? kN5DClassChar[o.cls] : '?') +
         " why=" + why;
}
// A frame of the dump, rebuilt (the simulator; the host round trip).
struct N5DDumpFrame {
  uint32_t frame = 0, pairs = 0;
  N5DFrameFacts facts;
  N5DIn in;
  std::string cls, refuse;
  std::vector<N5Pair> pr;
  std::vector<N5DLampIn> lamps;
  std::vector<uint8_t> have;  // pair lines seen
  std::string dev_cls;        // the per-pair cls= letters of the pair lines
  std::vector<std::string> dev_why;  // the per-pair why= of the pair lines
};
inline bool N5DParseFrameLine(const std::string& line, N5DDumpFrame& d) {
  if (line.find("n5 lamp-dump") == std::string::npos || N5DField(line, "kind") != "frame") return false;
  d = N5DDumpFrame{};
  const auto u = [&](const char* k, uint32_t& out) {
    const std::string s = N5DField(line, k);
    if (s.empty()) return false;
    out = uint32_t(std::strtoul(s.c_str(), nullptr, 0));
    return true;
  };
  uint32_t fok = 0, cok = 0, vok = 0, fam = 0, cone = 0, vic = 0, bins = 0;
  if (!u("f", d.frame) || !u("pairs", d.pairs) || !u("fok", fok) || !u("cok", cok) || !u("vok", vok) ||
      !u("foreign", d.facts.foreign) || !u("unpaired", d.facts.unpaired) || !u("fam", fam) || !u("cone", cone) ||
      !u("victims", vic) || !u("bins", bins))
    return false;
  d.facts.frame_ok = fok != 0;
  d.facts.carrier_ok = cok != 0;
  d.facts.view_ok = vok != 0;
  const long head = std::strtol(N5DField(line, "head").c_str(), nullptr, 10);
  const long tail = std::strtol(N5DField(line, "tail").c_str(), nullptr, 10);
  d.facts.head = head < 0 ? kN5NoIndex : uint32_t(head);
  d.facts.tail = tail < 0 ? kN5NoIndex : uint32_t(tail);
  uint32_t dim[4];
  if (!N5DParseU32s(N5DField(line, "dim"), ',', dim, 4)) return false;
  N5View& v = d.in.view;
  v.width = dim[0];
  v.height = dim[1];
  v.neg11 = dim[2] != 0;
  v.right = dim[3] != 0;
  float vf[11];
  if (!N5DParseHex(N5DField(line, "view"), vf, 11)) return false;
  v.vx = vf[0];
  v.vy = vf[1];
  v.vw = vf[2];
  v.vh = vf[3];
  v.hx = vf[4];
  v.hy = vf[5];
  v.zmin = vf[6];
  v.zmax = vf[7];
  v.o[0] = vf[8];
  v.o[1] = vf[9];
  v.w_near = vf[10];
  float ps[16];
  if (!N5DParseHex(N5DField(line, "ps"), ps, 16)) return false;
  std::memcpy(d.in.list.ps_c12, ps, 16);
  std::memcpy(d.in.list.ps_c15, ps + 4, 16);
  std::memcpy(d.in.list.ps_c208, ps + 8, 16);
  std::memcpy(d.in.list.ps_c209, ps + 12, 16);
  d.in.T = std::strtod(N5DField(line, "T").c_str(), nullptr);
  d.in.families = fam;
  d.in.cone = cone != 0;
  d.in.list.victims = vic != 0;
  d.in.list.bins = bins != 0;
  // no xt= field: a line of a v2-limited build or arm (the device refused > 2116 tiles)
  uint32_t xt = 0;
  d.in.list.max_tiles = u("xt", xt) ? xt : kN5DMaxTilesV2;
  d.cls = N5DField(line, "cls");
  d.refuse = N5DField(line, "refuse");
  d.pr.assign(d.pairs, N5Pair{});
  d.lamps.assign(d.pairs, N5DLampIn{});
  d.have.assign(d.pairs, 0);
  d.dev_cls.assign(d.pairs, '?');
  d.dev_why.assign(d.pairs, std::string());
  return true;
}
// A pair line into its frame (false: not a pair line of this frame, or malformed).
inline bool N5DParsePairLine(const std::string& line, N5DDumpFrame& d) {
  if (line.find("n5 lamp-dump") == std::string::npos || N5DField(line, "kind") != "pair") return false;
  if (uint32_t(std::strtoul(N5DField(line, "f").c_str(), nullptr, 10)) != d.frame) return false;
  const uint32_t k = uint32_t(std::strtoul(N5DField(line, "k").c_str(), nullptr, 10));
  if (k >= d.pairs) return false;
  N5Pair& p = d.pr[k];
  N5DLampIn& l = d.lamps[k];
  uint32_t ab[2];
  if (!N5DParseU32s(N5DField(line, "cmd"), '/', ab, 2)) return false;
  p.mark = ab[0];
  p.contrib = ab[1];
  if (!N5DParseU32s(N5DField(line, "vs"), '/', ab, 2)) return false;
  p.mark_vs = uint8_t(ab[0]);
  p.contrib_vs = uint8_t(ab[1]);
  p.family = uint8_t(std::strtoul(N5DField(line, "fam").c_str(), nullptr, 10));
  p.state = uint8_t(std::strtoul(N5DField(line, "st").c_str(), nullptr, 10));
  p.clip = uint8_t(std::strtoul(N5DField(line, "clip").c_str(), nullptr, 10));
  l.regs = N5DField(line, "regs") == "1";
  if (!N5DParseHex(N5DField(line, "c"), &l.src.vs[0][0], 48) || !N5DParseHex(N5DField(line, "mvp"), l.src.mark_vp, 16))
    return false;
  l.src.family = p.family;
  const std::string c = N5DField(line, "cls");
  d.dev_cls[k] = c.size() == 1 ? c[0] : '?';
  d.dev_why[k] = N5DField(line, "why");
  d.have[k] = 1;
  return true;
}

}  // namespace quest_n5
