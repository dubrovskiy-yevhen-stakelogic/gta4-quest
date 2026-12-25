// TAA DIRECT: TAA LITE's apply without the intermediate apply image. Pure decisions and models (host-tested:
// quest/deferred/tests/ nd_taa_direct_tests.cpp); the record lives in quest/deferred/nd_taa_direct.inc (included by
// nd_taa.inc).
//
// Today (gta4_quest_taa_direct 0, byte for byte unchanged): nd_taa_lite.comp stores the history (rgb, weight / 16) AND
// the apply image (the same rgb, the scene's alpha) over the rectangle, then vkCmdBlitImage apply -> target (RGBA, the
// rectangle, NEAREST) with the target's TRANSFER_DST round trip.
// Direct (gta4_quest_taa_direct 1): the resolve stores the history only (no kNdTaaLiteFlagApplyOut); one render scope on
// the target (LOAD / STORE, renderArea = scissor = the rectangle, no depth -> no rate attachment) draws one triangle
// whose fragment stage texelFetch-es the history slot written this frame and writes rgb with colorWriteMask R|G|B: the
// scene's alpha is never touched (RDR1 TaaPass.cpp's non-LITE apply mask). The apply image is neither written nor read.
//
// Exactness (only on an R8G8B8A8_UNORM target - TAIL's E): the history and the apply image are both RGBA8 stores of the
// same rgb value, so their rgb bytes are equal; the blit copies the apply image's 4 bytes, the direct draw writes the
// history's rgb bytes (NdTaaDirectFragCode: exact under round-to-nearest AND truncating float -> UNORM8 conversion) and
// keeps the target's alpha byte, which the apply image held as unorm8(texture(scene).a) = the same byte on RGBA8.
// Outside an eye's own window (the cheap path of the shader) the history rgb is the scene's rgb: the draw (or the
// stereo layer's window clip) leaves the target as the blit of unorm8(scene) would. On the RGBA16F 813 (TAIL refused:
// whole-eye frames, moved windows, oracle frames of other mechanisms) a fragment fp16 write differs from the blit's
// conversion: refused (kNdTaaDRFormat), the legacy store + blit runs for the whole frame.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// ---- the switch ----------------------------------------------------------------------------------------------------
inline constexpr uint32_t kNdTaaDirectOff = 0;
inline constexpr uint32_t kNdTaaDirectOn = 1;
// The measurement arm (NOT a mode to ship: no AA in the picture): on exactly the frames the direct path would take, no
// apply at all (neither the apply image nor the blit nor the draw: the cost of today's store + blit + target round trip,
// the ceiling of any apply rewrite), while TAA still counts as applied for SHARPEN AUTO (gta4_quest_taa_debug 16 lets the
// XR compositor switch QUALITY sharpening on after ~1 s - the H0b confound) - only the apply's GPU work differs.
inline constexpr uint32_t kNdTaaDirectCeiling = 2;
inline constexpr uint32_t kNdTaaDirectMax = 2;
// The pipeline is needed by the direct draw only.
inline bool NdTaaDirectNeedsPipe(uint32_t cvar) { return cvar == kNdTaaDirectOn; }

// ---- refusals (the frame falls back to today's store + blit; counted per 5 s window) ----------------------------------
// (Follow-up: "mode" and "moved" left the list - unreachable from TaaAtCommand: the decision runs only on LITE frames,
// and a moved rectangle resets every eye (reason mode), so `apply` is false and nothing is applied on either path. Both
// facts are still checked and fall back to today's path uncounted (kNdTaaDRIdle): the line never lists a reason that
// cannot happen.)
enum : uint32_t {
  kNdTaaDRDebug = 0,  // gta4_quest_taa_debug bit 4 / 8 (their own apply semantics: the 8-bit round trip, the history blit)
  kNdTaaDRTripped,    // the direct path's hang guard tripped (NdTaaDirectTrip), until the cvar goes 0 -> 1
  kNdTaaDRNfg,        // a N0 ceiling arm is armed (its guard drops scopes: the direct scope = a frame without AA)
  kNdTaaDRHgate,      // debug.gta4.xr_hgate is set (its tape cut candidates would see the direct scope; not combined)
  kNdTaaDRFormat,     // the target is not R8G8B8A8_UNORM (TAIL refused: 813 RGBA16F)
  kNdTaaDRWhole,      // a whole-eye frame (not windowed: refresh)
  kNdTaaDRTwin,       // two eyes without the history twin view
  kNdTaaDRFov,        // a one-shot post foveation hint is pending (the direct scope would take S3 / T4's rate map)
  kNdTaaDRPipe,       // the module / pipeline / set could not be made
  kNdTaaDRCount
};
inline constexpr const char* kNdTaaDRNames[kNdTaaDRCount] = {"debug", "tripped", "nfg", "hgate", "format",
                                                             "whole", "twin",    "fov", "pipe"};
// The decision's outcome when the frame is not a refusal.
inline constexpr uint32_t kNdTaaDRNone = kNdTaaDRCount;      // direct this frame
// today's path, not counted: not asked (cvar 0), nothing to apply, or an invariant the call site already holds
inline constexpr uint32_t kNdTaaDRIdle = kNdTaaDRCount + 1;

inline constexpr uint32_t kNdTaaDirectVkR8G8B8A8Unorm = 37;  // VK_FORMAT_R8G8B8A8_UNORM (static_assert in the .inc)
// gta4_quest_taa_debug bits the direct path leaves to today's path (nd_taa_logic.h kNdTaaDebugLiteApplyOnReset = 4,
// kNdTaaDebugLiteBlitHistory = 8; bit 16 has nothing to apply at all -> kNdTaaDRIdle through `apply`)
inline constexpr uint32_t kNdTaaDirectDebugRefused = 4u | 8u;

struct NdTaaDirectIn {
  uint32_t cvar = 0;           // gta4_quest_taa_direct (or debug.gta4.taa_direct)
  bool lite = false;           // NdTaaIsLite(mode)
  bool apply = false;          // lite_do_apply (NdTaaLiteApply: some processed eye kept its history; debug 16 -> false)
  uint32_t debug = 0;          // gta4_quest_taa_debug
  bool tripped = false;        // NdTaaDirectTrip::tripped
  uint32_t target_format = 0;  // VkFormat of the composite target this frame (TAIL: E's)
  bool windowed = false;       // GetScopeTreatment: both eyes windows
  bool changed = false;        // NdTaaLitePick's `changed` (rectangle moved this frame)
  uint32_t eyes = 1;           // 1 or 2
  bool twin = false;           // the history slot's twin view exists (eyes == 2)
  bool nfg = false;            // a N0 ceiling arm is armed (nfg_ceiling_bits_ / nfg_tape_bits_ non-zero)
  bool hgate = false;          // debug.gta4.xr_hgate is set (latched by the XR layer at the device's creation)
  bool post_hint = false;      // a one-shot post foveation hint is pending (vrs_post_kind_: hinted, scope not begun)
  bool pipe = false;           // module + pipeline + this slot's set ready
};

// The frame's direct-path decision: kNdTaaDRNone (direct), kNdTaaDRIdle (today's path, not counted) or a refusal.
// Every refusal is decided here, before the resolve drops the apply image: the refused frame runs today's store + blit.
inline uint32_t NdTaaDirectDecide(const NdTaaDirectIn& in) {
  if (in.cvar == kNdTaaDirectOff) return kNdTaaDRIdle;
  if (!in.lite) return kNdTaaDRIdle;   // (FULL 1 / 2: the call site runs on LITE frames only)
  if (!in.apply) return kNdTaaDRIdle;  // (every eye reset / debug 16: nothing is applied on either path)
  if (in.debug & kNdTaaDirectDebugRefused) return kNdTaaDRDebug;
  if (in.changed) return kNdTaaDRIdle;  // (a moved rectangle resets every eye: `apply` is false before; a guard only)
  if (in.tripped) return kNdTaaDRTripped;
  if (in.nfg) return kNdTaaDRNfg;
  if (in.hgate) return kNdTaaDRHgate;
  if (in.target_format != kNdTaaDirectVkR8G8B8A8Unorm) return kNdTaaDRFormat;
  if (!in.windowed) return kNdTaaDRWhole;
  if (in.eyes == 2 && !in.twin) return kNdTaaDRTwin;
  if (in.post_hint) return kNdTaaDRFov;
  if (!in.pipe) return kNdTaaDRPipe;
  return kNdTaaDRNone;
}
// The resolve stores the apply image: today's rule (NdTaaLiteApplyOut) unless the direct path runs; an oracle frame of
// the direct path stores it too (the reference it is compared against).
inline bool NdTaaDirectStoreApply(bool legacy_apply_out, bool direct, bool oracle) {
  return direct ? oracle : legacy_apply_out;
}

// ---- the fragment stage's output (nd_taa_direct.frag) ----------------------------------------------------------------
// The history texel's channel v (a UNORM8 code k read back as a float ~ k / 255) -> the value written: (round(v * 255) +
// 0.25) / 255, which a round-to-nearest conversion and a truncating one both store as k (exact without relying on the
// driver's float -> UNORM rule; the compute stores of the history and of the apply image share one rule anyway).
inline float NdTaaDirectFragValue(float v) { return (std::floor(v * 255.0f + 0.5f) + 0.25f) / 255.0f; }
// float -> UNORM8 (Vulkan's conversion; nearest = round to nearest, else truncation - the conservative driver).
inline uint32_t NdTaaDirectUnorm8(float f, bool nearest) {
  const double x = double(std::clamp(f, 0.0f, 1.0f)) * 255.0;
  return uint32_t(nearest ? std::floor(x + 0.5) : std::floor(x));
}
// The code the direct draw stores for a history code k whose sampled float is `v` (v ~ k / 255, maybe one ulp off).
inline uint32_t NdTaaDirectFragCode(float v, bool nearest, bool bias = true) {
  return NdTaaDirectUnorm8(bias ? NdTaaDirectFragValue(v) : v, nearest);
}

// ---- one RGBA8 texel after each path (the oracle's model) -------------------------------------------------------------
struct NdTaaTexel8 {
  uint8_t c[4] = {};
};
// Today: the blit writes the apply image's texel (rgb = the history's rgb codes, a = unorm8(scene alpha)).
inline NdTaaTexel8 NdTaaLegacyAfter(NdTaaTexel8 apply) { return apply; }
// Direct: rgb = the history's rgb codes through the fragment stage, a = the target's own alpha (mask R|G|B).
inline NdTaaTexel8 NdTaaDirectAfter(NdTaaTexel8 target, NdTaaTexel8 hist, bool nearest = true, bool mask_rgb = true) {
  NdTaaTexel8 o = target;
  for (int i = 0; i < 3; ++i) o.c[i] = uint8_t(NdTaaDirectFragCode(float(hist.c[i]) / 255.0f, nearest));
  if (!mask_rgb) o.c[3] = 255;  // (a negative control: RDR's kLite copy writes alpha 1.0)
  return o;
}

// ---- the oracle O-TD (same frame, both eyes, RGBA): the target after the direct draw (E), the apply image the legacy
// path would have blitted (A), the history slot written this frame (H), each read back over the rectangle -------------
struct NdTaaDirectCmp {
  uint64_t n = 0;           // texels compared
  uint64_t d_rgb = 0;       // texels with E.rgb != A.rgb
  uint64_t d_a = 0;         // texels with E.a != A.a
  uint64_t d_hist = 0;      // texels with E.rgb != H.rgb (the draw read another slot / texel)
  uint32_t max_d = 0;       // the largest channel difference E vs A
  uint64_t shift = 0;       // control: texels with E(x) != A(x + 1) (0 = a flat rectangle: nothing proven)
  uint64_t alpha_hist = 0;  // control: texels with H.a != A.a (0 = a history alpha write would go unseen)
  int32_t first_x = -1, first_y = -1;  // the first differing texel (E vs A)
};
// rows of `w` texels, `stride` bytes apart, 4 bytes per texel (the copies are tightly packed: stride = 4 w)
inline NdTaaDirectCmp NdTaaDirectCompare(const uint8_t* e, const uint8_t* a, const uint8_t* h, uint32_t w, uint32_t hgt,
                                         uint32_t stride) {
  NdTaaDirectCmp c;
  for (uint32_t y = 0; y < hgt; ++y) {
    const uint8_t* er = e + size_t(y) * stride;
    const uint8_t* ar = a + size_t(y) * stride;
    const uint8_t* hr = h + size_t(y) * stride;
    for (uint32_t x = 0; x < w; ++x) {
      const uint8_t* et = er + 4 * x;
      const uint8_t* at = ar + 4 * x;
      const uint8_t* ht = hr + 4 * x;
      ++c.n;
      bool rgb = false;
      for (int i = 0; i < 4; ++i) {
        const uint32_t d = uint32_t(std::abs(int(et[i]) - int(at[i])));
        c.max_d = std::max(c.max_d, d);
        if (d && i < 3) rgb = true;
      }
      if (rgb) ++c.d_rgb;
      if (et[3] != at[3]) ++c.d_a;
      if ((rgb || et[3] != at[3]) && c.first_x < 0) {
        c.first_x = int32_t(x);
        c.first_y = int32_t(y);
      }
      if (et[0] != ht[0] || et[1] != ht[1] || et[2] != ht[2]) ++c.d_hist;
      if (x + 1 < w) {
        const uint8_t* an = at + 4;
        if (et[0] != an[0] || et[1] != an[1] || et[2] != an[2] || et[3] != an[3]) ++c.shift;
      }
      if (ht[3] != at[3]) ++c.alpha_hist;
    }
  }
  return c;
}
enum : uint32_t { kNdTaaDVPass = 0, kNdTaaDVFail, kNdTaaDVVacuous, kNdTaaDVCount };
inline constexpr const char* kNdTaaDVNames[kNdTaaDVCount] = {"PASS", "FAIL", "VACUOUS"};
// PASS: every texel equal in all four channels and the draw's rgb = the history's; FAIL: any difference; VACUOUS:
// nothing compared, or a control that could not have caught a fault (a flat rectangle; the history alpha equal to the
// scene's everywhere).
inline uint32_t NdTaaDirectJudge(const NdTaaDirectCmp& c) {
  if (c.d_rgb || c.d_a || c.d_hist) return kNdTaaDVFail;
  if (!c.n || !c.shift || !c.alpha_hist) return kNdTaaDVVacuous;
  return kNdTaaDVPass;
}
// The oracle's sampling: every period-th direct frame (0 = never). The first direct frame is never sampled (warm-up).
inline bool NdTaaDirectOracleFrame(uint64_t direct_frames, uint32_t period) {
  return period && direct_frames && (direct_frames % period) == 0;
}

// ---- the hang guard (the bracket T0..T1 of TAA LITE, which holds the direct scope on the left eye) -------------------
// The sample is the whole LITE bracket: both eyes' compute, the left direct scope and - when the right eye is not async
// (stereo_tape.cpp RightSubmit: Deferred without async writes the right replay in order into the same buffer) - the
// right eye's scope too. On frames the direct path ran, the direct path goes off (today's path back, TAA stays on) until
// the cvar goes 0 -> 1 (Arm). A false trip costs only today's path, never TAA itself.
// Follow-up, the LITE trip's lesson (nd_taa.inc, fix: a single long sample at loading / Guardian / focus loss latched
// LITE off for the launch, so LITE has no trip any more):
//   * hard (the GPU-hang safety): ONE sample above hard_ns (gta4_quest_taa_direct_trip_ms, default 100 ms) - every
//     sample, exempt or not;
//   * slow: kRun counted samples IN A ROW above Limit() = max(kSlowFloorNs, kMedMul x the running median of the last
//     kMedWindow counted samples; the median from kMedMin samples on), capped at hard_ns;
//   * exempt (neither counted nor in the median; they break a run): the first kWarm direct frames after Arm() and after a
//     gap - a TAA frame without the direct path before it (loading, menus, refusals) or more than kGapNs of wall clock
//     since the last direct frame (pause, focus loss, Guardian). RecordFrame decides it when the frame is recorded.
struct NdTaaDirectTrip {
  static constexpr uint64_t kHardNsDefault = 100000000ull;  // 100 ms in one frame
  static constexpr uint64_t kSlowFloorNs = 16000000ull;     // (NdTaaTrip's floor: above a whole 72 Hz frame)
  static constexpr uint32_t kRun = 3;
  static constexpr uint32_t kWarm = 8;
  static constexpr uint32_t kMedMul = 3, kMedWindow = 32, kMedMin = 8;
  static constexpr uint64_t kGapNs = 250000000ull;  // wall clock between two direct frames that counts as a gap
  uint64_t hard_ns = kHardNsDefault;
  uint32_t slow = 0;             // counted samples in a row above Limit()
  uint64_t run_ns[kRun] = {};    // the run's samples (logged at a trip)
  bool tripped = false, hard = false;
  uint64_t trip_ns = 0, trip_limit_ns = 0;
  uint32_t trips = 0;
  uint64_t exempt = 0;  // exempt samples seen (the 5 s line; reset by the caller)
  // the warm-up (record side)
  uint32_t warm = kWarm;
  bool seen = false;
  uint64_t last_frame = 0, last_ns = 0;
  // the running median of counted samples
  uint64_t ring[kMedWindow] = {};
  uint32_t ring_n = 0, ring_pos = 0;
  uint64_t median_ns = 0;
  uint64_t Limit() const {
    uint64_t l = kSlowFloorNs;
    if (ring_n >= kMedMin) l = std::max(l, uint64_t(kMedMul) * median_ns);
    return std::min(l, hard_ns);
  }
  // A direct frame is recorded (`frame`: TAA's frame counter, advanced on every frame start; `now_ns`: a monotonic
  // clock): true = its sample is exempt from the slow rule.
  bool RecordFrame(uint64_t frame, uint64_t now_ns) {
    if (seen && (frame != last_frame + 1 || now_ns - last_ns > kGapNs)) warm = kWarm;
    seen = true;
    last_frame = frame;
    last_ns = now_ns;
    if (!warm) return false;
    --warm;
    return true;
  }
  // true when this sample trips the guard
  bool Note(uint64_t ns, bool is_exempt) {
    if (tripped) return false;
    if (ns > hard_ns) {
      tripped = hard = true;
      trip_limit_ns = hard_ns;
    } else if (is_exempt) {
      ++exempt;
      slow = 0;
      return false;
    } else {
      const uint64_t limit = Limit();  // (checked before the sample joins the median: a run never raises its own bar)
      if (ns > limit) {
        run_ns[slow % kRun] = ns;
        tripped = ++slow >= kRun;
        trip_limit_ns = limit;
      } else {
        slow = 0;
      }
      ring[ring_pos] = ns;
      ring_pos = (ring_pos + 1) % kMedWindow;
      if (ring_n < kMedWindow) ++ring_n;
      uint64_t v[kMedWindow];
      std::copy(ring, ring + ring_n, v);
      std::nth_element(v, v + ring_n / 2, v + ring_n);
      median_ns = ring_n >= kMedMin ? v[ring_n / 2] : 0;
    }
    if (tripped) {
      trip_ns = ns;
      ++trips;
    }
    return tripped;
  }
  void Arm() {
    tripped = hard = false;
    slow = 0;
    warm = kWarm;
    ring_n = ring_pos = 0;
    median_ns = 0;
  }
};
