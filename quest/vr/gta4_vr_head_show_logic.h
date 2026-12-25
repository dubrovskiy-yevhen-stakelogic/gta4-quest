// HEAD SHOW: RDR1 VR's distance rule for the player's head in first person, ALWAYS on (RDR1 vr/VrHeadShow.h:1-33), not
// only during a knock-down episode (KNOCK-DOWN VIEW, gta4_vr_knockdown_logic.h KnockView, which keeps its own machine).
// Pure logic: host-tested in quest/vr/tests/vr_head_show_tests.cpp; the glue is gta4_vr_head_hide.cpp
// (Gta4VrHeadShowStep, called by the camera hook with this frame's eye and the uncollapsed head joint).
//
// Ported from RDR1 verbatim:
//  - the state machine = gta4_vr_knock::ShowMachine (VrHeadShow.h Machine::step: shown after the eye stays above 40 cm
//    from the head joint for 100 ms; hidden at once under 28 cm (hideMs 0); the 28..40 cm band hides after 1 s; under
//    22 cm the inside guard hides at once; a head sample older than 200 ms holds, hides after 800 ms);
//  - parseCm "show hide inside [hat]" / parseMs "show hide [band]" (VrHeadShow.h:30-45, the same order / range checks);
//  - seatOff (VrHeadShow.h:136, Stepper::step: "MOUNTED in a vehicle seat - no HEAD SHOW there"): in any GTA IV vehicle
//    the rule is off and the head stays hidden (RDR1's vehicle seats are wagons / coaches; a horse is not a seat).
//  - the hat flag (VrHeadShow.h:107 hat(): the head shown and at least hatM away) is computed and logged only: GTA IV's
//    hats ride the skeleton collapse (HideHead), so a shown head shows its hat too (no separate hat filter, NOT RDR1).
// GTA IV adaptation (NOT RDR1): one step per camera frame (RDR1 steps per render plan: the same eye / head pair, the
// same verdict). The verdict feeds gta4_vr::HeadShown() (gta4_vr_head_show.h): the head hiding treats it like the
// external view (HideHead does not collapse, hook C refuses kExternal).
// Switch: VR menu WORLD > HEAD SHOW (key head_show: 0 KNOCK-DOWN ONLY = today, 1 RDR1); debug.gta4.vr_head_show 0 / 1
// wins when set; debug.gta4.vr_head_show_cm / _ms as RDR1's .headshowcm / .headshowms.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>

#include "gta4_vr_knockdown_logic.h"

namespace gta4_vr_head_show {

using Config = gta4_vr_knock::ShowConfig;
using Machine = gta4_vr_knock::ShowMachine;
using Input = gta4_vr_knock::ShowInput;

// VrHeadShow.h parseCm: "show hide inside [hat]" in cm; anything out of order or out of 5..300 cm gives the defaults.
inline Config ParseCm(Config c, const char* text) {
  const Config d{};
  if (!text || !*text) return c;
  float s{}, h{}, i{}, t{};
  const int n = std::sscanf(text, "%f %f %f %f", &s, &h, &i, &t);
  if (n == 3) t = d.hat_m * 100.f;
  if ((n != 3 && n != 4) || !(s > h && h > i && i >= 5.f && s <= 300.f && t > h && t <= 300.f)) {
    c.show_m = d.show_m;
    c.hide_m = d.hide_m;
    c.inside_m = d.inside_m;
    c.hat_m = d.hat_m;
    return c;
  }
  c.show_m = s / 100.f;
  c.hide_m = h / 100.f;
  c.inside_m = i / 100.f;
  c.hat_m = t / 100.f;
  return c;
}
// VrHeadShow.h parseMs: "show hide [band]" in ms.
inline Config ParseMs(Config c, const char* text) {
  const Config d{};
  if (!text || !*text) return c;
  float s{}, h{}, b{};
  const int n = std::sscanf(text, "%f %f %f", &s, &h, &b);
  if (n == 2) b = float(double(d.band_ns) / 1e6);
  if ((n != 2 && n != 3) || !(s >= 0.f && s <= 2000.f && h >= 0.f && h <= 5000.f && b >= 0.f && b <= 10000.f)) {
    c.show_ns = d.show_ns;
    c.hide_ns = d.hide_ns;
    c.band_ns = d.band_ns;
    return c;
  }
  c.show_ns = uint64_t(double(s) * 1e6);
  c.hide_ns = uint64_t(double(h) * 1e6);
  c.band_ns = uint64_t(double(b) * 1e6);
  return c;
}

// debug.gta4.vr_head_show "0" / "1" overrides the menu key head_show (0 KNOCK-DOWN ONLY, 1 RDR1).
inline int EffectiveMode(int menu_value, const char* prop) {
  if (prop && (prop[0] == '0' || prop[0] == '1') && prop[1] == 0) return prop[0] - '0';
  return menu_value == 1 ? 1 : 0;
}

struct Show {
  bool head = false, hat = false;
};
// One camera frame. mode 0 = off (the machine resets, nothing shown: the earlier behaviour); seat_off = in a
// vehicle. RDR1 Stepper::step: Config.on = false while seatOff (the machine hides and clears its timers).
inline Show Step(Machine& m, const Input& in, Config c, int mode, bool seat_off) {
  if (mode != 1 || seat_off) c.on = false;
  m.Step(in, c);
  Show s;
  s.head = m.shown;
  s.hat = m.shown && m.last_m >= c.hat_m;  // VrHeadShow.h hat()
  return s;
}

}  // namespace gta4_vr_head_show
