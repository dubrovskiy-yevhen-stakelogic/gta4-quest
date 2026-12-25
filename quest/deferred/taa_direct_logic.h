// The VR menu row GRAPHICS > TAA DIRECT and the three launch props of taafuse (quest/deferred/nd_taa_eye.inc,
// cx_window_prefix.h). Std only (nd_taa.inc, host tests). NOT the lever debug.gta4.taa_direct / gta4_quest_taa_direct
// (another path).
//
// The measured arm B of quest/tools/taaeye (Quest 3 cxwin A/B): debug.gta4.taa_full_img 1 + debug.gta4.cxwin 1 +
// debug.gta4.taa_eye 1 with TAA FULL and every forcing / diagnostic prop empty (TE_FORCING). The row ON reproduces
// exactly those three values and nothing else (no oracle / debug / stats / NF / ceiling prop).
//
// Precedence (a set prop wins, the same scheme as LAMP FAST / HUD CACHE):
//   * debug.gta4.taa_eye SET (non-empty, "0" too) -> the row is out: all three props keep their pre-row meaning
//     (taa_eye "0" = the path without the row; a runner's explicit arm is unchanged).
//   * debug.gta4.taa_eye EMPTY and the row ON -> taa_eye 1; debug.gta4.cxwin = 1 unless it is set (then its own
//     meaning: exactly "1"); debug.gta4.taa_full_img = 1 unless it is set (then its own value).
//   * debug.gta4.taa_eye EMPTY and the row OFF -> today's meaning of all three (empty = off / the cvar).
// Pre-row meanings (the 3S profile's / the reads in nd_taa.inc's prop block, every 64th TAA frame):
//   taa_eye  = max(0, prop)  with prop = set ? clamp(atoi, 0, 2): -1
//   cxwin    = len == 1 && text[0] == '1'
//   full_img = set ? clamp(atoi, 0, img_max): -1   (-1 = the cvar gta4_quest_taa_full_img)
// `len` = __system_property_get's return value, "set" = len > 0 && text[0] (nd_taa.inc's prop lambda).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace quest_taa_direct {

constexpr const char* kRowKey = "taa_direct";
constexpr int kRowDefault = 1;  // ON:

struct Pick {
  uint32_t eye = 0;      // TaaEyeGpu::request
  bool cxwin = false;    // TaaEyeGpu::crop_probe
  int img = -1;          // TaaFullVGpu::prop_img (-1 = the cvar)
  bool row_active = false;  // the row switched the path on (taa_eye empty, row ON)
  bool from_prop = false;   // debug.gta4.taa_eye was set: the row is out
};

inline bool IsSet(int len, const char* text) { return len > 0 && text && text[0]; }
inline int PropInt(int len, const char* text, int lo, int hi) {
  return IsSet(len, text) ? std::clamp(std::atoi(text), lo, hi) : -1;
}
inline const char* SrcName(const Pick& p) { return p.from_prop ? "prop" : "menu"; }

inline Pick Decide(int eye_len, const char* eye_text, int cx_len, const char* cx_text, int img_len,
                   const char* img_text, int row, int img_max) {
  Pick p;
  p.eye = uint32_t(std::max(0, PropInt(eye_len, eye_text, 0, 2)));
  p.cxwin = cx_len == 1 && cx_text && cx_text[0] == '1';
  p.img = PropInt(img_len, img_text, 0, img_max);
  p.from_prop = IsSet(eye_len, eye_text);
  if (!p.from_prop && row == 1) {
    p.row_active = true;
    p.eye = 1;
    if (!IsSet(cx_len, cx_text)) p.cxwin = true;
    if (!IsSet(img_len, img_text)) p.img = 1;
  }
  return p;
}

// why nd_taa_eye.inc TaaEyeStage refused the WINDOWED path (the taa-eye line's window= count), in the order of its
// checks. The windowed copy plan (cx_window_prefix.h kWidth / kHeight) is built for one eye size, 1440x1488: with
// another RENDER SIZE / eye size the row says ON but every windowed frame is refused (kWinSize) and stock TAA runs.
// Diagnostics only - the decision is the stage's own, unchanged.
enum WindowWhy : uint32_t {
  kWinOk = 0,
  kWinScope,      // render area not whole / not the TAA kind / dead / nfg skip / multiview (also on whole frames)
  kWinProbeOff,   // a windowed (cropped) scope while debug.gta4.cxwin / the row's cxwin is off
  kWinNotTail,    // a windowed scope on a frame N1 TAIL did not take (tail_only false)
  kWinSize,       // a windowed scope at an eye size the window plan was not built for (not kWidth x kHeight)
  kWinTreatment,  // the proposed attachment changes the stereo scope treatment (foveation / nfg)
  kWinCxwin,      // cxwin::Prepare / Record refused the frame's window plan
  kWinCount
};
inline const char* WindowWhyName(uint32_t w) {
  static const char* const kNames[kWinCount] = {"ok", "scope", "cxwin_off", "not_tail", "eye_size", "treatment",
                                                "window_plan"};
  return w < kWinCount ? kNames[w] : "?";
}
// The stage's first gate (before the P image exists): scope_ok = the whole render area, TAA kind 1, no dead / nfg
// skip, not multiview; crop = the frame's eye scope is windowed; plan_w / plan_h = cx_window_prefix.h's size.
inline WindowWhy StageWindowWhy(bool scope_ok, bool crop, bool crop_probe, bool tail_only, uint32_t width,
                                uint32_t height, uint32_t plan_w, uint32_t plan_h) {
  if (!scope_ok) return kWinScope;
  if (crop) {
    if (!crop_probe) return kWinProbeOff;
    if (!tail_only) return kWinNotTail;
    if (width != plan_w || height != plan_h) return kWinSize;
  }
  return kWinOk;
}
// Once per change: each refusal reason is logged the first time it is seen at an eye size; a new size starts over.
struct WindowLog {
  uint32_t mask = 0, width = 0, height = 0;
  bool Note(WindowWhy why, uint32_t w, uint32_t h) {
    if (why == kWinOk || why >= kWinCount) return false;
    if (w != width || h != height) {
      width = w;
      height = h;
      mask = 0;
    }
    const uint32_t bit = 1u << uint32_t(why);
    if (mask & bit) return false;
    mask |= bit;
    return true;
  }
};

}  // namespace quest_taa_direct
