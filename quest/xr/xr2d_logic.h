// XR2D: the pure part of the XR-2 draw (the ring slot -> swapchain write as a fullscreen-triangle draw through an
// SRGB attachment instead of vkCmdCopyImage). Props, the negative controls, the per-layer renderArea = scissor (from
// the XRW regions), the pre-recorded key, the draw / copy decision with its refusals, the trip / watchdog state
// machine, the launch calibration's pattern and judge, the in-process 127 / 128 counter, the barrier chain, the
// report fragment. Only std (+ the std-only xr_win_logic.h / xr_ts_logic.h); host test quest/xr/tests/xr2d_tests.cpp
// (run_xr2d_tests.sh).
// Off (debug.gta4.xr2_draw unset / 0 at ring creation): nothing of this runs (quest_xr.cpp tests one launch int).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "xr_ts_logic.h"   // XrTsWindow / XrTsSummarize (the draw pairs' window)
#include "xr_win_logic.h"  // XrwRect, XrwSwapchainRegions, XrwClamp

// ---- props -----------------------------------------------------------------------------------------------------------
constexpr int kXr2dConvNone = 0;
constexpr int kXr2dConvTable = 1;  // the proven G3 mode-3 shader (xr_g3_srgb_hw.frag): Byte(), then T[c][b]
constexpr int kXr2dConvView = 2;   // xr2d_srgb_view.frag: one fetch through an SRGB view of a MUTABLE ring
constexpr int kXr2dConvCount = 3;

// Negative controls (debug.gta4.xr2_draw_neg, hot; every one must be caught by xr_check, 7.3).
enum Xr2dNeg : int {
  kXr2dNegNone = 0,
  kXr2dNegShift = 1,  // read x + 1: in-rect differ > 0 on both eyes
  kXr2dNegPoke = 2,   // one byte per layer (R at the centre of the layer's rect, one step towards 128)
  kXr2dNegSwap = 7,   // 127 <-> 128 in every channel: differ == the count of 127 / 128 bytes in the judged rect
  kXr2dNegGrow = 8,   // renderArea and scissor grown by 8 px: the outside check must fail
};
constexpr int kXr2dGrowPx = 8;

inline long Xr2dParseLong(const char* text, long fallback) {
  if (!text || !*text) return fallback;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text) return fallback;
  return v;
}
// debug.gta4.xr2_draw: 1 / 2, anything else (unset, empty, garbage, 0, 3..) = 0 (copy).
// Default when debug.gta4.xr2_draw is unset: conv 2 (draw 0.14-0.26 ms vs copy 1.40-1.51 ms). "0" turns it off.
inline constexpr int kXr2dDrawDefault = 2;
inline int Xr2dParseDraw(const char* text) {
  const long v = Xr2dParseLong(text, 0);
  return (v == kXr2dConvTable || v == kXr2dConvView) ? int(v) : kXr2dConvNone;
}
// debug.gta4.xr2_draw_neg: 0 / 1 / 2 / 7 / 8 (anything else 0).
inline int Xr2dParseNeg(const char* text) {
  const long v = Xr2dParseLong(text, 0);
  return (v == kXr2dNegShift || v == kXr2dNegPoke || v == kXr2dNegSwap || v == kXr2dNegGrow) ? int(v) : 0;
}
inline bool Xr2dParseBool(const char* text) { return Xr2dParseLong(text, 0) == 1; }
// debug.gta4.xr2d_trip_us (drill only): the slow threshold in us; 0 / unset / garbage / out of 1..1000000 = default.
inline uint32_t Xr2dParseTripUs(const char* text) {
  const long v = Xr2dParseLong(text, 0);
  return (v >= 1 && v <= 1000000) ? uint32_t(v) : 0u;
}

// ---- ring usage (the value present at ring creation) --------------------------------------------------------------
struct Xr2dRingUsage {
  bool sampled = false;         // + VK_IMAGE_USAGE_SAMPLED_BIT (any nonzero launch value)
  bool mutable_format = false;  // + MUTABLE_FORMAT + VkImageFormatListCreateInfo{UNORM, SRGB} (launch value 2)
};
inline Xr2dRingUsage Xr2dRingUsageFor(int launch) {
  Xr2dRingUsage u;
  u.sampled = launch == kXr2dConvTable || launch == kXr2dConvView;
  u.mutable_format = launch == kXr2dConvView;
  return u;
}

// ---- the decision (4.5, 8.5) ----------------------------------------------------------------------------------------
enum Xr2dReason : int {
  kXr2dOn = 0,
  kXr2dOffProp,         // debug.gta4.xr2_draw 0 (hot)
  kXr2dOffNotLaunched,  // the ring was made without SAMPLED (prop unset / 0 at ring creation)
  kXr2dOffNoMutable,    // conv 2 asked, the ring is not MUTABLE (launch value 1)
  kXr2dOffCalibPending,
  kXr2dOffCalibFail,
  kXr2dOffObjects,      // a missing function, pipeline, view, set or table
  kXr2dOffCapture,
  kXr2dOffSkip,         // debug.gta4.xr2_skip
  kXr2dOffSc,           // sc != 0 (G3 B2)
  kXr2dOffExtent,       // ring extent != swapchain extent
  kXr2dOffG3,           // g3_mode_ != 0
  kXr2dOffPostOracle,   // gta4_quest_nd_post_oracle != 0 (o2 / o3 read the kReading slot on the game queue, 2)
  kXr2dOffTripped,
  kXr2dOffSuspended,
  kXr2dOffNoPair,       // a draw got no XR-2 timestamp pair (xr_ts unavailable / pool): no hard / slow trip, so none
  kXr2dReasonCount
};
inline const char* Xr2dReasonName(int r) {
  static const char* const kNames[kXr2dReasonCount] = {
      "on",      "prop 0",     "ring not SAMPLED at launch", "conv 2 needs a MUTABLE ring (launch 2)",
      "calibration pending", "calibration FAIL", "objects missing", "capture",
      "xr2_skip", "sc != 0",    "extent mismatch",            "g3_mode != 0",
      "nd_post_oracle on", "tripped", "suspended", "no XR-2 timestamp pair"};
  return (r >= 0 && r < kXr2dReasonCount) ? kNames[r] : "?";
}
// One token per reason (the report fragment).
inline const char* Xr2dReasonToken(int r) {
  static const char* const kTokens[kXr2dReasonCount] = {
      "on",       "prop0",    "not_launched", "no_mutable", "calib_pending", "calib_fail", "objects", "capture",
      "xr2_skip", "sc",       "extent",       "g3",         "post_oracle",   "tripped",    "suspended",
      "no_ts_pair"};
  return (r >= 0 && r < kXr2dReasonCount) ? kTokens[r] : "?";
}

// Calibration verdict per converter.
constexpr int kXr2dCalibPending = 0;
constexpr int kXr2dCalibPass = 1;
constexpr int kXr2dCalibFail = -1;

struct Xr2dDecideIn {
  int launch = 0;               // ring launch value (0: nothing runs)
  int prop = 0;                 // debug.gta4.xr2_draw now (hot)
  bool mutable_ring = false;    // the ring was made MUTABLE (+ format list)
  int calib[kXr2dConvCount] = {kXr2dCalibPending, kXr2dCalibPending, kXr2dCalibPending};  // [conv]
  bool objects_ok = false;      // pipeline + sets + views + table / ramp of the asked converter
  bool capture = false;
  bool skip = false;
  int sc = 0;
  bool extent_equal = false;
  int g3_mode = 0;
  uint32_t post_oracle = 0;
  bool tripped = false;
  bool suspended = false;
  bool ts_ok = true;  // the forced XR-2 pair can be armed (false after a draw found none: sticky for the launch)
};
struct Xr2dDecision {
  int conv = kXr2dConvNone;  // != 0: draw with this converter
  int reason = kXr2dOffProp;
};
// Pure: no state is changed (G3's mode, XRW's mode and the ring usage are inputs only).
inline Xr2dDecision Xr2dDecide(const Xr2dDecideIn& in) {
  Xr2dDecision d;
  const auto off = [&d](int why) {
    d.conv = kXr2dConvNone;
    d.reason = why;
    return d;
  };
  if (in.launch == kXr2dConvNone) return off(kXr2dOffNotLaunched);
  if (in.prop == kXr2dConvNone) return off(kXr2dOffProp);
  if (in.tripped) return off(kXr2dOffTripped);
  if (in.suspended) return off(kXr2dOffSuspended);
  if (!in.ts_ok) return off(kXr2dOffNoPair);
  if (in.g3_mode != 0) return off(kXr2dOffG3);
  if (in.sc != 0) return off(kXr2dOffSc);
  if (!in.extent_equal) return off(kXr2dOffExtent);
  if (in.post_oracle != 0) return off(kXr2dOffPostOracle);
  if (in.capture) return off(kXr2dOffCapture);
  if (in.skip) return off(kXr2dOffSkip);
  if (in.prop == kXr2dConvView && !in.mutable_ring) return off(kXr2dOffNoMutable);
  const int calib = in.calib[in.prop];
  if (calib == kXr2dCalibPending) return off(kXr2dOffCalibPending);
  if (calib != kXr2dCalibPass) return off(kXr2dOffCalibFail);
  if (!in.objects_ok) return off(kXr2dOffObjects);
  d.conv = in.prop;
  d.reason = kXr2dOn;
  return d;
}

// ---- per-layer rects (4.4 d) ------------------------------------------------------------------------------------------
// One drawn layer: renderArea = scissor = `area` (the copy rect, grown by neg 8), `copy` the rect the copy path would
// write (the outside judge), `src_eye` the ring image read (mono: the left one for both layers).
struct Xr2dLayer {
  XrwRect area{0, 0, 0, 0};
  XrwRect copy{0, 0, 0, 0};
  uint32_t layer = 0;
  uint32_t src_eye = 0;
};
inline XrwRect Xr2dGrow(const XrwRect& r, int px, uint32_t w, uint32_t h) {
  return XrwClamp(XrwRect{r.x0 - px, r.y0 - px, r.x1 + px, r.y1 + px}, w, h);
}
// win: the XRW copy rects of layer 0 / 1 (XrwSwapchainPlan; nullptr = the whole extent, as RecordCopy). extent = min
// of ring and swapchain (the draw requires them equal). Returns the layers to draw (0..2), in layer order.
inline uint32_t Xr2dRects(const XrwRect* win, uint32_t extent_w, uint32_t extent_h, bool right, int neg,
                          Xr2dLayer out[2]) {
  uint32_t n = 0;
  if (!win) {
    for (uint32_t layer = 0; layer < 2; ++layer) {
      out[n].copy = XrwFull(extent_w, extent_h);
      out[n].layer = layer;
      ++n;
    }
  } else {
    XrwCopyRegion regions[2];
    const uint32_t k = XrwSwapchainRegions(win, extent_w, extent_h, regions);
    for (uint32_t i = 0; i < k; ++i) {
      out[n].copy = XrwRect{regions[i].x, regions[i].y, regions[i].x + int32_t(regions[i].width),
                            regions[i].y + int32_t(regions[i].height)};
      out[n].layer = regions[i].dst_layer;
      ++n;
    }
  }
  for (uint32_t i = 0; i < n; ++i) {
    out[i].src_eye = (out[i].layer == 1 && right) ? 1u : 0u;
    out[i].area = neg == kXr2dNegGrow ? Xr2dGrow(out[i].copy, kXr2dGrowPx, extent_w, extent_h) : out[i].copy;
  }
  return n;
}

// The push constants (layout of G3Push: xr_g3.inc; quest_xr.cpp static_asserts the size). Zero on every live buffer.
struct Xr2dPush {
  int32_t shift[2] = {0, 0};
  int32_t poke[2] = {0, 0};
  int32_t poke_on = 0;  // xr_g3_srgb_hw.frag: != 0 poke; xr2d_srgb_view.frag (kNeg): 1 poke, 2 swap 127 <-> 128
};
inline Xr2dPush Xr2dPushFor(int conv, int neg, const Xr2dLayer& l) {
  Xr2dPush p;
  if (neg == kXr2dNegShift) p.shift[0] = 1;
  if (neg == kXr2dNegPoke) {
    p.poke[0] = (l.copy.x0 + l.copy.x1) / 2;
    p.poke[1] = (l.copy.y0 + l.copy.y1) / 2;
    p.poke_on = 1;
  }
  if (neg == kXr2dNegSwap && conv == kXr2dConvView) p.poke_on = 2;  // conv 1: the swapped table (its own set)
  return p;
}
// The conv-2 negative-control pipeline (kNeg = true: UNORM source view, ramp output) is used for negs 2 and 7.
inline bool Xr2dUsesNegPipeline(int conv, int neg) {
  return conv == kXr2dConvView && (neg == kXr2dNegPoke || neg == kXr2dNegSwap);
}
// Descriptor-set variant per (conv, neg): 0 table (ring UNORM + T), 1 table neg7 (ring UNORM + T swapped), 2 view (ring
// SRGB + ramp), 3 view neg (ring UNORM + ramp).
constexpr int kXr2dSetVariants = 4;
inline int Xr2dSetVariant(int conv, int neg) {
  if (conv == kXr2dConvTable) return neg == kXr2dNegSwap ? 1 : 0;
  return Xr2dUsesNegPipeline(conv, neg) ? 3 : 2;
}

// ---- pre-recorded key fragment (4.5) -----------------------------------------------------------------------------------
struct Xr2dKey {
  uint8_t conv = 0, neg = 0;
  uint64_t set_gen = 0;  // the generation of the ring views / sets the buffer names
};
inline bool operator==(const Xr2dKey& a, const Xr2dKey& b) {
  return a.conv == b.conv && a.neg == b.neg && a.set_gen == b.set_gen;
}
inline bool operator!=(const Xr2dKey& a, const Xr2dKey& b) { return !(a == b); }

// ---- trip / watchdog (8.2, 8.3) --------------------------------------------------------------------------------------
struct Xr2dTripConfig {
  double hard_us = 8000.0;  // one draw pair above it: latch
  double slow_us = 4000.0;  // 3 consecutive pairs above it: latch (debug.gta4.xr2d_trip_us lowers it for the drill)
  int slow_count = 3;
  int64_t watchdog_ms = 500;  // a pending draw submit older than this: a fence event
  int64_t rearm_ms = 30000;   // a suspension re-arms after this long with no event
};
enum Xr2dTripEvent : int {
  kXr2dTripNone = 0,
  kXr2dTripHard,     // latched
  kXr2dTripSlow,     // latched
  kXr2dTripSuspend,  // first fence event of the launch
  kXr2dTripFence,    // second fence event: latched
  kXr2dTripRearm,    // the suspension ended
};
inline const char* Xr2dTripKindName(int k) {
  return k == kXr2dTripHard ? "hard" : (k == kXr2dTripSlow ? "slow" : (k == kXr2dTripFence ? "fence" : "none"));
}
struct Xr2dTrip {
  bool tripped = false;    // latched for the launch (copy path)
  int kind = kXr2dTripNone;
  double trip_us = 0.0;    // the pair / fence age (us) that tripped
  bool suspended = false;
  int64_t last_event_ms = 0;
  int fence_events = 0;
  int consecutive = 0;     // slow pairs in a row

  // A draw's XR-2 pair (us). Copies are never noted (a copy pair between draws does not break a slow run: only draw
  // pairs are a sequence here).
  Xr2dTripEvent NotePair(double us, const Xr2dTripConfig& c) {
    if (tripped) return kXr2dTripNone;
    if (us > c.hard_us) return Latch(kXr2dTripHard, us);
    if (us > c.slow_us) {
      if (++consecutive >= c.slow_count) return Latch(kXr2dTripSlow, us);
    } else {
      consecutive = 0;
    }
    return kXr2dTripNone;
  }
  // A pending draw older than the watchdog limit (or a bounded wait that ran out): the first suspends, the second in
  // the launch latches. One stall = one event: while suspended no draw is submitted (Xr2dDecide refuses), so an event
  // then comes from a draw submitted before the suspension (the same stall: another record of the latch, or a check's
  // bounded wait and the watchdog on the same submit); it only restarts the re-arm clock.
  Xr2dTripEvent FenceEvent(int64_t now_ms, double age_us) {
    if (tripped) return kXr2dTripNone;
    if (suspended) {
      last_event_ms = now_ms;
      return kXr2dTripNone;
    }
    ++fence_events;
    last_event_ms = now_ms;
    if (fence_events >= 2) {
      suspended = false;
      return Latch(kXr2dTripFence, age_us);
    }
    suspended = true;
    return kXr2dTripSuspend;
  }
  // Once per decision: a suspension re-arms after rearm_ms without an event.
  Xr2dTripEvent Tick(int64_t now_ms, const Xr2dTripConfig& c) {
    if (suspended && !tripped && now_ms - last_event_ms >= c.rearm_ms) {
      suspended = false;
      return kXr2dTripRearm;
    }
    return kXr2dTripNone;
  }

 private:
  Xr2dTripEvent Latch(int k, double us) {
    tripped = true;
    kind = k;
    trip_us = us;
    return Xr2dTripEvent(k);
  }
};
// Watchdog test: a draw submitted at submit_ms (0 = none) and still pending at now_ms.
inline bool Xr2dWatchdogFires(int64_t submit_ms, int64_t now_ms, const Xr2dTripConfig& c) {
  return submit_ms > 0 && now_ms - submit_ms > c.watchdog_ms;
}

// ---- launch calibration (4.3) -------------------------------------------------------------------------------------------
constexpr uint8_t kXr2dFill = 0x5A;  // target prefill (a buffer copy: raw bytes, not an sRGB-encoded clear)
// The source pattern: 256 x 4 code rows, b = (x + 61 * (y / 4)) & 255; row y % 4: (b, b, b, b), (b, 255-b, b^0x55,
// 255-b) and its rotations by 1 and 2. Every code appears in every channel many times (row kind 0 alone: all of them).
inline void Xr2dCalibPixel(uint32_t x, uint32_t y, uint8_t out[4]) {
  const uint8_t b = uint8_t((x + 61u * (y / 4u)) & 255u);
  const uint8_t v[4] = {b, uint8_t(255u - b), uint8_t(b ^ 0x55u), uint8_t(255u - b)};
  switch (y % 4u) {
    case 0:
      out[0] = out[1] = out[2] = out[3] = b;
      break;
    case 1:
      for (int c = 0; c < 4; ++c) out[c] = v[c];
      break;
    case 2:
      for (int c = 0; c < 4; ++c) out[c] = v[(c + 1) & 3];
      break;
    default:
      for (int c = 0; c < 4; ++c) out[c] = v[(c + 2) & 3];
      break;
  }
}
inline void Xr2dCalibPattern(uint8_t* rgba, uint32_t w, uint32_t h) {
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) Xr2dCalibPixel(x, y, rgba + (size_t(y) * w + x) * 4);
}
// The unaligned, XRW-like renderArea per layer (different per layer): for 1440 x 1488, L x 37..1403 / y 21..1467,
// R x 251..1440 / y 21..1467. Small extents (host tests) keep both non-empty.
inline void Xr2dCalibRects(uint32_t w, uint32_t h, XrwRect out[2]) {
  const int32_t W = int32_t(w), H = int32_t(h);
  const int32_t mx = std::min<int32_t>(37, W / 8), my = std::min<int32_t>(21, H / 8);
  out[0] = XrwRect{mx, my, W - mx, H - my};
  const int32_t rx = W >= 1440 ? 251 : W / 6 + 1;
  out[1] = XrwRect{rx, my, W, H - my};
}
inline uint8_t Xr2dSwap127(uint8_t b) { return b == 127 ? 128 : (b == 128 ? 127 : b); }

struct Xr2dCalibResult {
  uint64_t in_n = 0, in_ok = 0;    // bytes inside the renderArea; equal to the expected byte
  uint64_t out_n = 0, out_ok = 0;  // bytes outside; still kXr2dFill
  uint64_t changed_in = 0;         // inside: target != source (the neg7 control's differ)
  uint64_t expected_swap = 0;      // inside: source bytes equal to 127 or 128
  void Add(const Xr2dCalibResult& o) {
    in_n += o.in_n;
    in_ok += o.in_ok;
    out_n += o.out_n;
    out_ok += o.out_ok;
    changed_in += o.changed_in;
    expected_swap += o.expected_swap;
  }
  bool Pass() const { return in_n > 0 && in_ok == in_n && out_ok == out_n; }
  // The neg7 pass: every byte is sigma(source), the differ equals the 127 / 128 count exactly (and is not 0).
  bool ControlOk() const { return Pass() && expected_swap > 0 && changed_in == expected_swap; }
};
// One target layer against the source (same extent, RGBA8). swap: the expected byte is sigma(b) (the neg7 pass).
inline Xr2dCalibResult Xr2dCalibJudgeLayer(const uint8_t* src, const uint8_t* tgt, uint32_t w, uint32_t h,
                                           const XrwRect& area, bool swap) {
  Xr2dCalibResult r;
  const XrwRect a = XrwClamp(area, w, h);
  for (uint32_t y = 0; y < h; ++y) {
    const bool row_in = !XrwEmpty(a) && int32_t(y) >= a.y0 && int32_t(y) < a.y1;
    const size_t base = size_t(y) * w * 4;
    for (uint32_t x = 0; x < w; ++x) {
      const bool in = row_in && int32_t(x) >= a.x0 && int32_t(x) < a.x1;
      for (uint32_t c = 0; c < 4; ++c) {
        const size_t i = base + size_t(x) * 4 + c;
        if (in) {
          ++r.in_n;
          const uint8_t want = swap ? Xr2dSwap127(src[i]) : src[i];
          r.in_ok += tgt[i] == want;
          r.changed_in += tgt[i] != src[i];
          r.expected_swap += (src[i] == 127 || src[i] == 128);
        } else {
          ++r.out_n;
          r.out_ok += tgt[i] == kXr2dFill;
        }
      }
    }
  }
  return r;
}

// The calibration control of converter 2 (which does not read the table): the swapped-table pass `tgt` judged against
// the conv 1 pass `ref`, over the inside bytes conv 1 got right (ref == src): there every byte must be sigma(src), and
// the differ must equal the 127 / 128 count (ControlOk). It proves the judge catches an exact swap without depending on
// the raw f0 table being exact everywhere (f0 exact: every inside byte is counted and this equals the conv 1 control).
// Outside: still 0x5A.
inline Xr2dCalibResult Xr2dCalibJudgeControl(const uint8_t* src, const uint8_t* ref, const uint8_t* tgt, uint32_t w,
                                             uint32_t h, const XrwRect& area) {
  Xr2dCalibResult r;
  const XrwRect a = XrwClamp(area, w, h);
  for (uint32_t y = 0; y < h; ++y) {
    const bool row_in = !XrwEmpty(a) && int32_t(y) >= a.y0 && int32_t(y) < a.y1;
    const size_t base = size_t(y) * w * 4;
    for (uint32_t x = 0; x < w; ++x) {
      const bool in = row_in && int32_t(x) >= a.x0 && int32_t(x) < a.x1;
      for (uint32_t c = 0; c < 4; ++c) {
        const size_t i = base + size_t(x) * 4 + c;
        if (in) {
          if (ref[i] != src[i]) continue;  // conv 1 itself was wrong here: not the control's byte
          ++r.in_n;
          r.in_ok += tgt[i] == Xr2dSwap127(src[i]);
          r.changed_in += tgt[i] != src[i];
          r.expected_swap += (src[i] == 127 || src[i] == 128);
        } else {
          ++r.out_n;
          r.out_ok += tgt[i] == kXr2dFill;
        }
      }
    }
  }
  return r;
}

// In-process count of RGBA bytes equal to 127 or 128 inside `rect` (the neg7 expectation of xr_check, 7.3: counted
// from capture_mapped_, not from the RGB-only PPMs).
inline size_t Xr2dCount127128(const uint8_t* rgba, uint32_t w, uint32_t h, const XrwRect& rect) {
  const XrwRect r = XrwClamp(rect, w, h);
  if (XrwEmpty(r)) return 0;
  size_t n = 0;
  for (int32_t y = r.y0; y < r.y1; ++y) {
    const uint8_t* row = rgba + (size_t(y) * w + size_t(r.x0)) * 4;
    for (size_t i = 0; i < size_t(r.x1 - r.x0) * 4; ++i) n += (row[i] == 127 || row[i] == 128);
  }
  return n;
}

// The xr_check control verdict per neg (differ / outside per eye, expectations as 7.3). Only the layers the draw wrote
// are judged (XRW can leave one out). VACUOUS: the check could not have caught the control (neg 2: no poke inside a
// judged rect; neg 7: no 127 / 128 byte in the judged rects; neg 8: the outside check did not run; no layer drawn), so
// it proves nothing either way. neg 0 / unknown: FAILED (no control).
enum Xr2dControlVerdict : int { kXr2dControlFailed = 0, kXr2dControlOk = 1, kXr2dControlVacuous = 2 };
inline const char* Xr2dControlName(int v) {
  return v == kXr2dControlOk ? "CONTROL_OK" : (v == kXr2dControlVacuous ? "CONTROL_VACUOUS" : "CONTROL_FAILED");
}
struct Xr2dControlIn {
  int neg = 0;
  bool drawn[2] = {true, true};  // the layer was drawn in this submit
  size_t differ[2] = {0, 0};
  size_t expected_swap[2] = {0, 0};  // neg 7
  bool outside_judged = false;       // neg 8 needs the outside check
  size_t outside_diff[2] = {0, 0};
  bool poke_in_rect[2] = {true, true};
};
inline int Xr2dControlCaught(const Xr2dControlIn& in) {
  const bool any_drawn = in.drawn[0] || in.drawn[1];
  switch (in.neg) {
    case kXr2dNegShift: {
      if (!any_drawn) return kXr2dControlVacuous;
      for (int e = 0; e < 2; ++e)
        if (in.drawn[e] && in.differ[e] == 0) return kXr2dControlFailed;
      return kXr2dControlOk;
    }
    case kXr2dNegPoke: {
      bool any_poke = false;
      for (int e = 0; e < 2; ++e) {
        if (!in.drawn[e]) continue;
        if (in.differ[e] != (in.poke_in_rect[e] ? 1u : 0u)) return kXr2dControlFailed;
        any_poke = any_poke || in.poke_in_rect[e];
      }
      return any_poke ? kXr2dControlOk : kXr2dControlVacuous;
    }
    case kXr2dNegSwap: {
      size_t expected = 0;
      for (int e = 0; e < 2; ++e) {
        if (!in.drawn[e]) continue;
        if (in.differ[e] != in.expected_swap[e]) return kXr2dControlFailed;
        expected += in.expected_swap[e];
      }
      return expected > 0 ? kXr2dControlOk : kXr2dControlVacuous;
    }
    case kXr2dNegGrow:
      if (!in.outside_judged || !any_drawn) return kXr2dControlVacuous;
      return (in.outside_diff[0] > 0 || in.outside_diff[1] > 0) ? kXr2dControlOk : kXr2dControlFailed;
    default:
      return kXr2dControlFailed;
  }
}

// ---- the xr_check judge of a check that drew (7.1) ------------------------------------------------------------------
// The capture buffer (ring-extent RGBA8 images): 0 / 1 ring L / R after the draw (RecordCheck), 2 / 3 target layer
// 0 / 1 after it, 4 / 5 ring L / R before it (the precheck: "ring pre"), 6 / 7 target layer 0 / 1 before it (the
// precheck, debug.gta4.xr2d_check_outside 1 under XRW). Mono (right false): ring image 0 / 4 only.
constexpr uint32_t kXr2dImgRingPost = 0, kXr2dImgTargetPost = 2, kXr2dImgRingPre = 4, kXr2dImgTargetPre = 6;
constexpr uint32_t kXr2dCheckImages = 8;
struct Xr2dCheckIn {
  const uint8_t* capture = nullptr;  // kXr2dCheckImages ring-extent images
  uint32_t w = 0, h = 0;
  bool right = false;
  bool target_judged = false;  // images 6 / 7 were read (the outside check)
  const Xr2dLayer* layers = nullptr;
  uint32_t n = 0;  // the layers drawn (Xr2dRects of this submit)
  int conv = 0, neg = 0;
  XrwRect judged[2] = {};     // the in-rect judge's rects (xrw_check2_, or the full extent)
  size_t differ[2] = {0, 0};  // WriteCheck's in-rect differ per eye (target post vs ring post)
};
struct Xr2dCheckOut {
  bool prepost = false;  // ring pre == ring post (every byte of the slot)
  const char* outside = "n/a";
  size_t outside_diff[2] = {0, 0};
  int control = -1;  // Xr2dControlVerdict; -1: neg 0 (no control)
  Xr2dControlIn control_in;
  bool fail = false;  // pre / post or outside differ
};
inline Xr2dCheckOut Xr2dJudgeCheck(const Xr2dCheckIn& in) {
  Xr2dCheckOut out;
  const size_t image = size_t(in.w) * in.h * 4;
  const uint8_t* b = in.capture;
  out.prepost = std::memcmp(b + image * kXr2dImgRingPre, b + image * kXr2dImgRingPost, image) == 0 &&
                (!in.right ||
                 std::memcmp(b + image * (kXr2dImgRingPre + 1), b + image * (kXr2dImgRingPost + 1), image) == 0);
  if (in.target_judged) {
    for (uint32_t layer = 0; layer < 2; ++layer) {
      XrwRect copy{0, 0, 0, 0};  // a layer the draw left out: all of it is outside
      for (uint32_t i = 0; i < in.n; ++i)
        if (in.layers[i].layer == layer) copy = in.layers[i].copy;
      out.outside_diff[layer] = XrwCompare(b + image * (kXr2dImgTargetPre + layer),
                                           b + image * (kXr2dImgTargetPost + layer), in.w, in.h, copy)
                                    .outside;
    }
    out.outside = (out.outside_diff[0] || out.outside_diff[1]) ? "DIFF" : "kept";
  }
  if (in.neg != kXr2dNegNone) {
    Xr2dControlIn& c = out.control_in;
    c.neg = in.neg;
    c.outside_judged = in.target_judged;
    for (int eye = 0; eye < 2; ++eye) {
      c.drawn[eye] = false;
      c.poke_in_rect[eye] = false;
      c.differ[eye] = in.differ[eye];
      c.outside_diff[eye] = out.outside_diff[eye];
      const uint8_t* source = b + image * (kXr2dImgRingPost + ((eye == 1 && in.right) ? 1u : 0u));
      c.expected_swap[eye] = Xr2dCount127128(source, in.w, in.h, in.judged[eye]);
      const XrwRect j = XrwClamp(in.judged[eye], in.w, in.h);
      for (uint32_t i = 0; i < in.n; ++i) {
        if (in.layers[i].layer != uint32_t(eye)) continue;
        c.drawn[eye] = true;
        const Xr2dPush p = Xr2dPushFor(in.conv, kXr2dNegPoke, in.layers[i]);
        c.poke_in_rect[eye] =
            !XrwEmpty(j) && p.poke[0] >= j.x0 && p.poke[0] < j.x1 && p.poke[1] >= j.y0 && p.poke[1] < j.y1;
      }
    }
    out.control = Xr2dControlCaught(c);
  }
  out.fail = !out.prepost || (in.target_judged && (out.outside_diff[0] || out.outside_diff[1]));
  return out;
}

// ---- the barrier chain of one draw record (4.4 a, b, f, g) ----------------------------------------------------------------
// Numeric values = the Vulkan enums (quest_xr.cpp static_asserts each one), so the host test reads the real chain.
constexpr uint32_t kXr2dLayoutUndefined = 0;
constexpr uint32_t kXr2dLayoutColor = 2;       // COLOR_ATTACHMENT_OPTIMAL
constexpr uint32_t kXr2dLayoutShaderRead = 5;  // SHADER_READ_ONLY_OPTIMAL
constexpr uint32_t kXr2dLayoutTransferSrc = 6; // TRANSFER_SRC_OPTIMAL
constexpr uint32_t kXr2dStageTop = 0x1;
constexpr uint32_t kXr2dStageFragment = 0x80;
constexpr uint32_t kXr2dStageColorOutput = 0x400;
constexpr uint32_t kXr2dStageTransfer = 0x1000;
constexpr uint32_t kXr2dAccessShaderRead = 0x20;
constexpr uint32_t kXr2dAccessColorRead = 0x80;
constexpr uint32_t kXr2dAccessColorWrite = 0x100;
constexpr uint32_t kXr2dAccessTransferRead = 0x800;
enum Xr2dImage : int { kXr2dImgTarget = 0, kXr2dImgRingL, kXr2dImgRingR };
struct Xr2dBarrier {
  int image = kXr2dImgTarget;
  uint32_t old_layout = 0, new_layout = 0, src_access = 0, dst_access = 0;
  uint32_t layers = 1;
};
struct Xr2dBarrierCall {
  uint32_t src_stage = 0, dst_stage = 0;
  uint32_t count = 0;
  Xr2dBarrier b[2];
};
// Before the passes: (a) the target (keep: COLOR_ATTACHMENT under XRW, else UNDEFINED) -> COLOR_ATTACHMENT, both
// layers; (b) ring L (and R when it differs) TRANSFER_SRC -> SHADER_READ_ONLY, src TRANSFER | FRAGMENT_SHADER access 0
// (chains with earlier same-queue transfer reads and draws), dst FRAGMENT_SHADER / SHADER_READ.
inline uint32_t Xr2dBarriersBefore(bool keep_target, bool distinct_right, Xr2dBarrierCall out[2]) {
  out[0] = Xr2dBarrierCall{};
  out[0].src_stage = kXr2dStageTop;
  out[0].dst_stage = kXr2dStageColorOutput;
  out[0].count = 1;
  out[0].b[0] = Xr2dBarrier{kXr2dImgTarget, keep_target ? kXr2dLayoutColor : kXr2dLayoutUndefined, kXr2dLayoutColor,
                            0, kXr2dAccessColorWrite, 2};
  out[1] = Xr2dBarrierCall{};
  out[1].src_stage = kXr2dStageTransfer | kXr2dStageFragment;
  out[1].dst_stage = kXr2dStageFragment;
  out[1].count = distinct_right ? 2 : 1;
  for (uint32_t i = 0; i < out[1].count; ++i) {
    out[1].b[i] = Xr2dBarrier{i == 0 ? kXr2dImgRingL : kXr2dImgRingR, kXr2dLayoutTransferSrc, kXr2dLayoutShaderRead, 0,
                              kXr2dAccessShaderRead, 1};
  }
  return 2;
}
// After the passes: (f) ring -> TRANSFER_SRC (src FRAGMENT_SHADER / 0, dst TRANSFER / TRANSFER_READ: every later reader
// sees today's state); (g) the target COLOR_ATTACHMENT -> COLOR_ATTACHMENT (src COLOR_ATTACHMENT_OUTPUT / WRITE, dst
// COLOR_ATTACHMENT_OUTPUT / READ, as G3RecordPass's ending barrier; not RecordCopy's TRANSFER_DST one).
inline uint32_t Xr2dBarriersAfter(bool distinct_right, Xr2dBarrierCall out[2]) {
  out[0] = Xr2dBarrierCall{};
  out[0].src_stage = kXr2dStageFragment;
  out[0].dst_stage = kXr2dStageTransfer;
  out[0].count = distinct_right ? 2 : 1;
  for (uint32_t i = 0; i < out[0].count; ++i) {
    out[0].b[i] = Xr2dBarrier{i == 0 ? kXr2dImgRingL : kXr2dImgRingR, kXr2dLayoutShaderRead, kXr2dLayoutTransferSrc, 0,
                              kXr2dAccessTransferRead, 1};
  }
  out[1] = Xr2dBarrierCall{};
  out[1].src_stage = kXr2dStageColorOutput;
  out[1].dst_stage = kXr2dStageColorOutput;
  out[1].count = 1;
  out[1].b[0] = Xr2dBarrier{kXr2dImgTarget, kXr2dLayoutColor, kXr2dLayoutColor, kXr2dAccessColorWrite,
                            kXr2dAccessColorRead, 2};
  return 2;
}

// ---- the report (9) ---------------------------------------------------------------------------------------------------
struct Xr2dStats {
  uint32_t draws = 0, copies = 0;  // XR-2 submits of the window with / without the draw
  uint32_t suspends = 0, trips = 0;
  XrTsWindow pairs;                // the draws' XR-2 pairs (us; always timed)
  XrTsWindow copy_pairs;           // the copies' XR-2 pairs (us; timed while gta4_quest_xr_ts is on)
  void Reset() {
    draws = copies = suspends = trips = 0;
    pairs.Reset();
    copy_pairs.Reset();
  }
};
// "xr2d[on conv draws copies susp trip neg mean_us p90_us max_us; copy n mean_us p90_us max_us]" (the body of the
// "xr2d line:", a line of its own: logcat cuts the XR present line at ~1 KB). Reorders the windows, resets nothing.
inline int Xr2dFormatReport(char* out, size_t size, bool on, int conv, int neg, const char* reason, Xr2dStats& st) {
  const XrTsStats s = XrTsSummarize(st.pairs);
  const XrTsStats c = XrTsSummarize(st.copy_pairs);
  return std::snprintf(out, size,
                       "xr2d[on=%d conv=%d draws=%u copies=%u susp=%u trip=%u neg=%d mean_us=%.0f p90_us=%.0f "
                       "max_us=%.0f; copy n=%u mean_us=%.0f p90_us=%.0f max_us=%.0f%s%s]",
                       int(on), conv, st.draws, st.copies, st.suspends, st.trips, neg, s.mean_us, s.p90_us, s.max_us,
                       c.n, c.mean_us, c.p90_us, c.max_us, on ? "" : " off=", on ? "" : reason);
}
