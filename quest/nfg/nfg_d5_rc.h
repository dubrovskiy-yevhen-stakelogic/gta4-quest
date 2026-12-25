// N0 "D5 root cause": the pure part of the D5 FAIL instrumentation. D5 (quest/deferred/nd_d5.inc) was killed with
// O-D5 at 114 FAIL and a blind negative control (630 / 766 samples CONTROL_BLIND); the cause was never found. N0
// records, per O-D5 sample, the facts the spec lists and classifies every FAIL:
//   * the XRW / window of the sample's frame (stereo_tape NdEyeWindowFrame bits: 1 windows on, 2 whole eyes, 8
//     windows changed) and the eye window rects of the last windowed scope (stereo_tape NfgEyeWindow);
//   * whole-eye frames (bit 2);
//   * the d529 stencil generation between the resolve that fed P1 and the reader (the stencil writer serial of the
//     alias source at plan time vs at the sampled draw: a write in between = a stale-stencil class);
//   * the VRS / window edge: where the diff bbox sits relative to the window rect (outside, within edge_px of its
//     border, inner);
//   * the controls: a negative-control sample whose compared region has no pixel (px = 0) is VACUOUS, not BLIND
//     (the D5 lesson: a control that cannot see is reported apart, never counted as a pass of the check).
// The renderer side (quest/nfg/nfg_d5_rc.inc) logs `GTA4NFG d5rc ...` per sample and dumps the A / B readback pair of
// the first FAILs; quest/tools/m49/d5_rc.py reads both.
//
// Pure header: std only (host test quest/nfg/tests/nfg_phase_test.cpp). Included inside namespace
// rex::graphics::gta4_native by quest/deferred/nd_d5.inc and at global scope by the test.
#pragma once

#include <cstdint>

namespace quest_nfg {

struct NfgD5Ctx {
  uint32_t win_bits = 0;          // NdEyeWindowFrame bits of the sample's frame (0: not a recorded stereo frame)
  uint64_t win_serial = 0;
  bool has_rect = false;          // the window rects below are valid
  int32_t rect[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};  // [eye] x0, y0, x1, y1 (exclusive)
  uint64_t st_plan = 0;           // the alias source's stencil writer serial at plan time
  uint64_t st_draw = 0;           // ... at the sampled reader's draw
  uint32_t frame = 0;
};

enum NfgD5Class : uint8_t {
  kD5None = 0,       // no diff
  kD5WholeEye,       // the frame rendered whole eyes (no window)
  kD5StencilGen,     // the stencil was rewritten between P1's source resolve and the reader
  kD5OutsideWindow,  // every diff pixel lies outside the eye window
  kD5WindowEdge,     // the diff bbox reaches within edge_px of the window border
  kD5NoWindow,       // no window rect known (a frame outside the tape or before the first windowed scope)
  kD5Inner,          // strictly inside the window, stencil unchanged: the unexplained class
  kD5ClassCount
};
inline constexpr const char* kD5ClassNames[kD5ClassCount] = {"none",        "whole_eye", "stencil_gen", "outside_window",
                                                             "window_edge", "no_window", "inner"};
inline const char* D5ClassName(uint32_t c) { return c < kD5ClassCount ? kD5ClassNames[c] : "?"; }

// bbox: x0, y0, x1, y1 (exclusive) of the differing pixels; diff: their count.
inline NfgD5Class D5Classify(const NfgD5Ctx& ctx, uint32_t eye, uint64_t diff, int32_t x0, int32_t y0, int32_t x1,
                             int32_t y1, int32_t edge_px = 8) {
  if (!diff) return kD5None;
  if (ctx.win_bits & 2u) return kD5WholeEye;
  if (ctx.st_plan && ctx.st_draw && ctx.st_plan != ctx.st_draw) return kD5StencilGen;
  if (!ctx.has_rect || eye > 1) return kD5NoWindow;
  const int32_t* r = ctx.rect[eye];
  if (x1 <= r[0] || x0 >= r[2] || y1 <= r[1] || y0 >= r[3]) return kD5OutsideWindow;
  if (x0 < r[0] + edge_px || y0 < r[1] + edge_px || x1 > r[2] - edge_px || y1 > r[3] - edge_px) return kD5WindowEdge;
  return kD5Inner;
}

// Control accounting over a run: a control sample must DIFFER (CONTROL_OK); one that compared no pixel is VACUOUS.
struct NfgD5Controls {
  uint64_t ok = 0, blind = 0, vacuous = 0;
  void Note(uint64_t px, uint64_t diff) {
    if (!px) ++vacuous;
    else if (diff) ++ok;
    else ++blind;
  }
  // The N0 gate: CONTROL_OK >= 99 % of the controls that could see.
  double OkShare() const { return ok + blind ? double(ok) / double(ok + blind) : 0.0; }
  bool Seeing() const { return ok + blind > 0 && OkShare() >= 0.99; }
};

}  // namespace quest_nfg
