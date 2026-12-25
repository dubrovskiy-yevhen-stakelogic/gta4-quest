// VRSCOV: which fragment-coverage pipelines keep 1x1 shading under the foveation rate map. Std only
// (graphics_system.cpp, quest_menu.cpp, host tests).
//
//   mode 0 = as it is: every coverage pipeline (alpha-to-mask and plain alpha test, use_late_module) stays 1x1.
//   mode 1 = a coverage pipeline that only alpha-tests (alpha-to-mask off) takes the rate map like every other draw;
//            alpha-to-mask pipelines stay 1x1. With alpha-to-mask off ComputeXenosAlphaToMask returns the full mask and
//            the alpha test discards the whole coarse fragment, so nothing vanishes: the cutout edge is as coarse as the
//            rate map there. Not exact against outside the 1x1 circle (foliage alpha-test edges at coarse size).
//   mode 2 = DIAGNOSTIC (wrong picture: foliage loses pixels outside the 1x1 circle, as in earlier versions):
//            alpha-to-mask pipelines take the rate map too (prices the remaining 1x1 pipelines). Prop only; the row
//            never gives it.
//   mode 3 = 1 + an alpha-to-mask pipeline of a 1-sample target created with the coarse-mask TWIN of its fragment module
//            takes the rate map (the 3S line, quest/q3svrs/q3s_a2c_coarse.h q3svrs::KeepsOneByOne; the 3S PROFILE sets
//            debug.gta4.q3s_vrscov 3). Prop only; the row never gives it. (unify: the Quest 3 port's parse turned "3"
//            into 0, which would have lost the 3S profile's mode 3 silently.)
//
// Precedence (launch-only, read once at the first pipeline creation; a set prop wins, the LAMP FAST scheme):
//   debug.gta4.q3s_vrscov set (non-empty) -> q3svrs::ParseLever: exactly "1" / "2" / "3" =
//   1 / 2 / 3, anything else ("0" too) = 0. Empty -> the VR menu row GRAPHICS > FOLIAGE VRS as SAVED in vr_settings.txt (menu::SavedAtLaunch;
//   no file / no key = kRowDefault = ALPHA-TEST): row 1 (ALPHA-TEST) = 1, anything else = 0.
// `len` is __system_property_get's return value (0 = unset or empty), `text` the value it wrote.
#pragma once

#include <cstdint>

namespace quest_vrscov {

constexpr const char* kRowKey = "foliage_vrs";
constexpr int kRowDefault = 1;  // ALPHA-TEST; Quest 3 night K4 price ~-0.5 ms Wr. Was 0.
constexpr const char* kProp = "debug.gta4.q3s_vrscov";
constexpr int kPropModeMax = 3;  // = q3svrs::kLeverMax (the 3S line's coarse-mask twin mode; xr_menu_tests checks it)

struct Pick {
  int mode = 0;
  bool from_prop = false;  // true: the prop decided (the row was not consulted)
};

inline const char* SrcName(const Pick& p) { return p.from_prop ? "prop" : "menu"; }

inline Pick Choose(int len, const char* text, int row) {
  Pick p;
  if (len > 0) {
    p.from_prop = true;
    p.mode = text[0] >= '1' && text[0] <= '0' + kPropModeMax && text[1] == 0 ? text[0] - '0' : 0;
  } else {
    p.mode = row == 1 ? 1 : 0;
  }
  return p;
}

// The pipeline shades 1x1 under the rate map (combiner KEEP; stereo_tape.cpp t_cov_hint). Non-coverage pipelines never.
// a2c_twin: the pipeline is created with its module's coarse-mask twin (mode 3 only). The renderer decides with
// q3svrs::KeepsOneByOne; this is the same table (xr_menu_tests.cpp compares the two on every input).
inline bool Keeps1x1(bool coverage, int mode, uint32_t alpha_to_mask_enable, bool a2c_twin = false) {
  if (!coverage) return false;
  if (mode == 1) return alpha_to_mask_enable != 0;
  if (mode == 2) return false;
  if (mode == 3) return alpha_to_mask_enable != 0 && !a2c_twin;
  return true;  // mode 0 (and any unknown mode):
}

}  // namespace quest_vrscov
