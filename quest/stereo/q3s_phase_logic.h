// Q3S PHASE: the two periodic heavy recorder frames of the Quest 3S profile, as two exact levers, both off unless their
// property is set. Pure logic (std only): host test quest/stereo/tests/q3s_phase_tests.cpp (run_q3s_phase_tests.sh).
// The device
// part: quest/stereo/stereo_tape.cpp (UpdateEyeWindows, hgs::FrameBegin), the debt call of N1 (quest/n1/n1_cvars.inc).
//
// A. debug.gta4.q3s_whole - the scheduled whole-eye frame (every debug.gta4.eye_window_refresh-th frame, 32). That
//    frame exists to rewrite what windowed frames never touch: the image OUTSIDE the eye windows (E's and 885's
//    periphery, 813 / 823 outside the window, the luminance chain's source, the TAA history). On it every fast path
//    that is proven only for windowed frames refuses (N1 TAIL / F2 "whole_eye", the direct TAA eye, CXF2, CX252's P2 /
//    F1 pair, the N2 MAT skip, the fog edge): +4.7 ms GPU on the 3S night route.
//    When both eye windows ARE the whole image (fractions exactly 0, 0, 1, 1 - the 3S profile) there is no outside:
//    every windowed frame already writes every texel the whole-eye frame would, through paths whose output is the
//    same picture. The lever then lets the scheduled frame stay an ordinary windowed frame ("routed"), but only while
//    this is proven for the whole stretch since the last REAL whole-eye frame:
//      * the windows are known, exactly full, equal to the previous frame's and to the anchor's (the windows of the
//        last real whole-eye frame); every frame since the anchor was windowed with those windows;
//      * no consumer asked for a real one (debt: N1's periphery_init - E's periphery is revalidated only by a
//        whole-eye write);
//      * past the start-up (frame > 128, as before).
//    Otherwise the scheduled frame is a real whole-eye frame exactly as today (and becomes the new anchor).
//      ""/"0"  off (today)        "1"  route whenever proven        "2".."64"  route, but every N-th scheduled refresh
//      in a row stays real (a real whole-eye frame at least every N * refresh frames)
//    Anything else: off, counted bad.
// B. debug.gta4.q3s_k2census - the period of the K2 census frame (hg_split_logic.h Planner::CensusDue: the first 64
//    eligible frames, then 1 in 32). A census frame is never cut and CxFullPermitV1 refuses on it, so the levers behind
//    the K2 cut are off for that frame: +2.4 ms GPU. Its result (the census map F and the GPU EMA) has one consumer
//    left in this tree: Planner::Warm() (true forever after the first valid census); the cut itself is structural
//    (hgs::Cx2Plan: at the verified G exit, "never consult an ordinal plan"), PlanCuts / PickK are not called.
//      ""/"0"  32 (today)         "2".."1048576"  1 census in that many eligible frames (after the first 64)
//    Anything else (1 would make every frame a census): 32, counted bad.
// The 120-frame line (only while either property is non-empty; "0" = today's behaviour with the counters):
//   Q3SPH whole: mode= frames= special= cheap= refused=<why:n,..|-> real= debt= bad= | k2: period= eligible= census=
//         reserved= warm= bad=
// cumulative since the launch (a lost line loses nothing): special = scheduled refresh frames with known windows,
// cheap = of them rendered windowed (routed), refused = why the others stayed real, real = whole-eye frames rendered
// (any cause).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace quest_q3sph {

// ---------------------------------------------------------------------------------------------- property values --

inline constexpr int kWholeOff = 0, kWholeRoute = 1, kWholeEveryMax = 64;
inline constexpr uint32_t kCensusToday = 32, kCensusMax = 1048576;
inline constexpr uint64_t kWholeWarmFrames = 128;  // (the start-up bound: no routing before frame 129)

// A decimal number of at most 7 digits; false: empty, a non-digit, too long.
inline bool ParseUint(const char* s, int len, uint32_t* out) {
  if (!s || len <= 0 || len > 7) return false;
  uint32_t v = 0;
  for (int i = 0; i < len; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10u + uint32_t(s[i] - '0');
  }
  *out = v;
  return true;
}
// debug.gta4.q3s_whole (len: __system_property_get's result; <= 0 = unset).
inline int ParseWhole(const char* s, int len, bool* bad) {
  *bad = false;
  if (!s || len <= 0) return kWholeOff;
  uint32_t v = 0;
  if (!ParseUint(s, len, &v) || v > uint32_t(kWholeEveryMax)) {
    *bad = true;
    return kWholeOff;
  }
  return int(v);
}
// debug.gta4.q3s_k2census.
inline uint32_t ParseCensus(const char* s, int len, bool* bad) {
  *bad = false;
  if (!s || len <= 0) return kCensusToday;
  uint32_t v = 0;
  if (!ParseUint(s, len, &v) || v == 1u || v > kCensusMax) {
    *bad = true;
    return kCensusToday;
  }
  return v ? v : kCensusToday;
}

// ---------------------------------------------------------------------------------------------- A: the whole frame --

// Why a scheduled refresh frame was (not) routed. kWhRouted: rendered windowed.
enum WholeWhy : int {
  kWhRouted = 0,
  kWhOff,        // the lever is off
  kWhUnknown,    // the eye windows are not known this frame (theater, no FOV yet): whole anyway
  kWhNotFull,    // a window is not the whole image: the scheduled frame is needed
  kWhWarmup,     // frame <= kWholeWarmFrames
  kWhPrevWhole,  // the previous frame was not a windowed one
  kWhMoved,      // the windows differ from the previous frame's or from the anchor's
  kWhNoAnchor,   // no real whole-eye frame with these windows yet, or a frame since it was not theirs
  kWhDebt,       // a consumer asked for a real whole-eye frame
  kWhEvery,      // mode N: the N-th scheduled refresh in a row stays real
  kWhCount
};
inline const char* WholeWhyName(int w) {
  static const char* const k[kWhCount] = {"routed", "off",   "unknown",  "notfull", "warmup",
                                          "prevwhole", "moved", "noanchor", "debt",    "every"};
  return w >= 0 && w < kWhCount ? k[w] : "?";
}

// Both windows are the whole image for an attachment of ANY size: the fractions are exactly 0, 0, 1, 1 (EyeWindowRect
// floors / ceils f * size: only these give the full rectangle whatever the size).
inline bool WindowsFull(const float win[2][4]) {
  for (int e = 0; e < 2; ++e)
    if (!(win[e][0] == 0.0f && win[e][1] == 0.0f && win[e][2] == 1.0f && win[e][3] == 1.0f)) return false;
  return true;
}
// The same for an image of w x h whose windows went through quest_vrswin::SnapWindow . The rectangle EyeWindowRect
// makes of them (floor / ceil, vrs_window_logic.h WindowRect) is the whole image; the neighbour frames use the very
// same fractions.
inline bool WindowsFullRect(const float win[2][4], uint32_t w, uint32_t h) {
  if (!w || !h) return false;
  for (int e = 0; e < 2; ++e) {
    const float* f = win[e];
    if (!(f[0] >= 0.0f && f[1] >= 0.0f && f[2] <= 1.0f && f[3] <= 1.0f)) return false;
    if (std::floor(f[0] * float(w)) != 0.0f || std::floor(f[1] * float(h)) != 0.0f) return false;
    if (std::ceil(f[2] * float(w)) < float(w) || std::ceil(f[3] * float(h)) < float(h)) return false;
  }
  return true;
}
inline bool SameWindows(const float a[2][4], const float b[2][4]) { return std::memcmp(a, b, 8 * sizeof(float)) == 0; }

// The recorder's history (UpdateEyeWindows; kept whether or not the lever is on, so that it can be switched on live).
struct WholeState {
  bool anchor = false;         // a real whole-eye frame with known windows happened, every frame since had its windows
  float anchor_win[2][4] = {};
  bool prev_valid = false, prev_on = false;  // the previous frame: seen, rendered windowed
  float prev_win[2][4] = {};
  uint32_t routed_run = 0;     // scheduled refreshes routed since the last real whole-eye frame
};
struct WholeIn {
  int mode = kWholeOff;
  uint64_t frame = 0;       // UpdateEyeWindows' frame counter (1-based)
  bool scheduled = false;   // refresh > 0 && frame % refresh == 0
  bool known = false;       // quest_xr::EyeWindow filled both windows
  bool debt = false;        // a consumer asked for a real whole-eye frame since the last one
  uint32_t eye_w = 0, eye_h = 0;  // the eye image (0: only the exact fractions count as the whole image)
};
// A scheduled frame with the lever on: may it stay windowed? win: this frame's windows (snapped as the frame uses
// them). Reads the state only.
inline int WholeDecide(const WholeState& s, const WholeIn& in, const float win[2][4]) {
  if (in.mode == kWholeOff) return kWhOff;
  if (!in.known) return kWhUnknown;
  if (!WindowsFull(win) && !WindowsFullRect(win, in.eye_w, in.eye_h)) return kWhNotFull;
  if (in.frame <= kWholeWarmFrames) return kWhWarmup;
  if (!s.prev_valid || !s.prev_on) return kWhPrevWhole;
  if (!SameWindows(win, s.prev_win)) return kWhMoved;
  if (!s.anchor) return kWhNoAnchor;
  if (!SameWindows(win, s.anchor_win)) return kWhMoved;
  if (in.debt) return kWhDebt;
  if (in.mode >= 2 && s.routed_run + 1u >= uint32_t(in.mode)) return kWhEvery;
  return kWhRouted;
}
// The frame's outcome into the history. on: the frame renders windowed (g_win_on); known: its windows were filled
// (win is this frame's; else win is ignored); routed: a scheduled frame kept windowed by the lever.
inline void WholeNote(WholeState& s, bool on, bool known, bool routed, const float win[2][4]) {
  if (!on) {
    // a real whole-eye frame: the anchor, when its windows are known (an unknown one - theater - anchors nothing: the
    // windows that come back are compared with nothing)
    s.anchor = known;
    if (known) std::memcpy(s.anchor_win, win, sizeof(s.anchor_win));
    s.routed_run = 0;
  } else {
    if (s.anchor && !SameWindows(win, s.anchor_win)) s.anchor = false;  // (the windows moved since the anchor)
    if (routed) ++s.routed_run;
  }
  s.prev_valid = true;
  s.prev_on = on;
  if (known) std::memcpy(s.prev_win, win, sizeof(s.prev_win));
  else s.prev_on = false;  // (unknown windows are never a windowed frame)
}

// --------------------------------------------------------------------------------------------------------- the debt --
// The scheduled whole-eye frame is the KEY frame of state machines that wait for "an in-frame whole-eye write" whatever
// the windows are N2's MAT stays `warming` (P1' and the legacy P1 both write every frame, n2.h N2MatWarm), N1's F2-E
// stays refused at the arm (`f2ewin[ref]`: the windows "moved" at the first TAIL frame and only a whole-eye frame
// clears N1F2WinHist.dirty; T1 is recorded every frame, CXF2 stage never runs), N1's E waits in `periphery_init`. Each
// of them asks while it waits; the next scheduled refresh is then real (kWhDebt) - the delay is today's (<= one period)
// - and pays every ask at once. An ask made during a real whole-eye frame is that frame's own business (the consumer's
// state flips at its end): not counted, or each event would cost two real frames.
enum WholeAsk : int {
  kAskPeriphery = 0,  // N1 S0 / TAIL: periphery_init (E's periphery)
  kAskF2Win,          // N1 F2-E: the window history is dirty (N1F2WinRefuse)
  kAskMat,            // N2 MAT: warming / twin (no whole-eye dual write yet)
  kAskCount
};
inline const char* WholeAskName(int who) {
  static constexpr const char* kNames[kAskCount] = {"periphery", "f2win", "mat"};
  return who >= 0 && who < kAskCount ? kNames[who] : "?";
}
inline bool AskCounts(int who, bool frame_whole) { return who >= 0 && who < kAskCount && !frame_whole; }

// ---------------------------------------------------------------------------------------------- the 120-frame line --

inline constexpr uint32_t kLineEvery = 120;
struct Stats {
  // A (UpdateEyeWindows)
  uint64_t frames = 0, special = 0, cheap = 0, real = 0, debt_asks = 0;
  uint64_t refused[kWhCount] = {};
  uint64_t asks[kAskCount] = {};  // (frames a consumer asked on, by consumer; debt_asks = their sum)
  uint32_t whole_bad = 0;
  // B (hgs::FrameBegin)
  uint64_t k2_eligible = 0, k2_census = 0, k2_reserved = 0;
  uint32_t census_bad = 0;
};
// One frame of A into the counters. scheduled / known / on as WholeIn / WholeNote; why: WholeDecide's answer on a
// scheduled frame with known windows (ignored otherwise).
inline void CountWhole(Stats& st, bool scheduled, bool known, bool on, int why) {
  ++st.frames;
  if (!on) ++st.real;
  if (!scheduled || !known) return;
  ++st.special;
  if (on) ++st.cheap;
  else if (why > kWhRouted && why < kWhCount) ++st.refused[why];
}
inline int FormatLine(char* out, size_t n, int mode, uint32_t period, bool warm, const Stats& st) {
  char why[192];
  int w = 0;
  why[0] = 0;
  for (int i = kWhRouted + 1; i < kWhCount; ++i) {
    if (!st.refused[i] || w >= int(sizeof(why)) - 32) continue;
    w += std::snprintf(why + w, sizeof(why) - size_t(w), "%s%s:%llu", w ? "," : "", WholeWhyName(i),
                       static_cast<unsigned long long>(st.refused[i]));
  }
  if (!w) std::snprintf(why, sizeof(why), "-");
  char ask[96];
  w = 0;
  ask[0] = 0;
  for (int i = 0; i < kAskCount; ++i) {
    if (!st.asks[i] || w >= int(sizeof(ask)) - 32) continue;
    w += std::snprintf(ask + w, sizeof(ask) - size_t(w), "%s%s:%llu", w ? "," : "", WholeAskName(i),
                       static_cast<unsigned long long>(st.asks[i]));
  }
  if (!w) std::snprintf(ask, sizeof(ask), "-");
  return std::snprintf(out, n,
                       "Q3SPH whole: mode=%d frames=%llu special=%llu cheap=%llu refused=%s real=%llu debt=%llu "
                       "ask=%s bad=%u | k2: period=%u eligible=%llu census=%llu reserved=%llu warm=%u bad=%u",
                       mode, static_cast<unsigned long long>(st.frames), static_cast<unsigned long long>(st.special),
                       static_cast<unsigned long long>(st.cheap), why, static_cast<unsigned long long>(st.real),
                       static_cast<unsigned long long>(st.debt_asks), ask, st.whole_bad, period,
                       static_cast<unsigned long long>(st.k2_eligible), static_cast<unsigned long long>(st.k2_census),
                       static_cast<unsigned long long>(st.k2_reserved), unsigned(warm), st.census_bad);
}

}  // namespace quest_q3sph
