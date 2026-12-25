#pragma once
// IK4 hook B: the VR menu row WORLD AND HUD > AIM ARM (quest/xr/quest_menu.cpp key "aim_arm") resolved against the four
// debug props of the aim re-assert. Pure logic, std only; host-tested in quest/vr/tests/vr_arm_hookb_tests.cpp
// (TestAimArmMenu).
//
//   row 0 GAME        today's behaviour: the props' own values, empty = 0 (no hook B, no weapon re-placement).
//   row 1 HAND        the re-assert at P (sub_828D5D90) that put the game hand on ours on the headset:
//                     debug.gta4.vr_arm_hookb 4, _how 0 (re-solve), _when 2 (whenever the chain differs from our
//                     write), vr_arm_wfollow 3 (the weapon placed on our wrist at both sites).
//   row 2 HAND RIGID  the same with _how 1 (RDR1's rigid re-assert).
// The props win as ONE group (owner rule, as PAIR DELIVERY: "a set prop wins, 0 too"): when ANY of the four props is
// set, the menu is ignored and every one of the four takes its prop, an empty one the built-in default (= today's
// reading exactly). Unlike PAIR DELIVERY's two independent props, these four are one configuration: the unattended
// runner (quest/tools/m52/vr_f1_fixed_run.sh) sets only some of them and names the rest "-" = 0 in its run marker, so a
// per-prop mix with a saved HAND row would run another how / when than the marker says.
// Acts only while the RDR1 arm IK is on (VR menu ARM IK = RDR1 or debug.gta4.vr_arm_rdr 1): with it off the row's
// values are not applied (source kSrcArmOff; hook B and wfollow are 0 anyway: ReadArmRdrSettings stores 0 while
// vr_arm_rdr is off). Hot: ReadArmRdrSettings re-reads the row (menu::Setting) and the props every 500 ms and stores
// relaxed atomics that every hook loads per call: no restart.
#include <algorithm>
#include <cstddef>
#include <cstdio>

namespace gta4_vr_aimarm {

enum Row : int { kGame = 0, kHand = 1, kHandRigid = 2 };
constexpr int kRows = 3;
enum Src : int { kSrcDefault = 0, kSrcProp = 1, kSrcMenu = 2, kSrcArmOff = 3 };

// The menu's values of rows 1 / 2 (gta4_vr_arm_hookb.h: mode 4 = write at P, how 0 re-solve / 1 rigid, when 2 =
// whenever the chain differs from our last write; gta4_vr_arm_wfollow.h: 3 = re-place at both weapon sites).
constexpr int kMenuHookb = 4, kMenuWhen = 2, kMenuWfollow = 3;

inline int ClampRow(int row) { return std::clamp(row, 0, kRows - 1); }
inline const char* RowName(int row) {
  static const char* const kNames[kRows] = {"GAME", "HAND", "HAND RIGID"};
  return kNames[ClampRow(row)];
}
inline const char* SrcName(int src) {
  switch (src) {
    case kSrcProp: return "prop";
    case kSrcMenu: return "menu";
    case kSrcArmOff: return "default (menu ignored: RDR1 arm IK off)";
    default: return "default";
  }
}

// One prop: set = its text was non-empty (value = its atoi); empty = not set.
struct Prop {
  bool set = false;
  int value = 0;
};
struct Props {
  Prop hookb, how, when, wfollow;
  bool Any() const { return hookb.set || how.set || when.set || wfollow.set; }
};
struct Values {
  int hookb = 0, how = 0, when = 0, wfollow = 0;
};
struct Resolved {
  Values v;
  int src = kSrcDefault;
};

// props: the four props; row: the menu row; arm_on: the RDR1 arm IK switch (vr_arm_rdr / ARM IK) as resolved now;
// d: the built-in defaults (gta4_vr_arm_body.h ArmRdrConfig: all 0). The caller clamps the values as before.
inline Resolved Resolve(const Props& p, int row, bool arm_on, const Values& d) {
  Resolved r;
  r.v = d;
  if (p.Any()) {
    r.src = kSrcProp;
    if (p.hookb.set) r.v.hookb = p.hookb.value;
    if (p.how.set) r.v.how = p.how.value;
    if (p.when.set) r.v.when = p.when.value;
    if (p.wfollow.set) r.v.wfollow = p.wfollow.value;
    return r;
  }
  const int k = ClampRow(row);
  if (k == kGame) return r;  // today: the defaults
  if (!arm_on) {
    r.src = kSrcArmOff;
    return r;
  }
  r.src = kSrcMenu;
  r.v.hookb = kMenuHookb;
  r.v.how = k == kHandRigid ? 1 : 0;
  r.v.when = kMenuWhen;
  r.v.wfollow = kMenuWfollow;
  return r;
}

// The ranges the hooks accept (gta4_vr_arm_hookb.h modes 0..6, how 0..2, when 0..2; gta4_vr_arm_wfollow.h 0..3): the
// values ReadArmRdrSettings stores (the clamps live here, under the host test, not in the glue). Field for field;
// nothing else changes.
constexpr int kMaxHookb = 6, kMaxHow = 2, kMaxWhen = 2, kMaxWfollow = 3;
inline Values Clamped(const Values& v) {
  Values c;
  c.hookb = std::clamp(v.hookb, 0, kMaxHookb);
  c.how = std::clamp(v.how, 0, kMaxHow);
  c.when = std::clamp(v.when, 0, kMaxWhen);
  c.wfollow = std::clamp(v.wfollow, 0, kMaxWfollow);
  return c;
}
// The order ReadArmRdrSettings stores the two groups' atomics in at a switch: wfollow on (the weapon placed on OUR
// wrist) is only ever visible together with hook B's mode already stored, so the one in-between placement of a switch
// never puts the weapon on our wrist while the arm is still the game's. true = store hook B (how, when, mode) FIRST and
// wfollow after it (the new wfollow is on: a switch-on, or no switch); false = wfollow first (now off: a switch-off
// takes the weapon back to the game's placement before the arm).
inline bool HookbBeforeWfollow(int new_wfollow) { return new_wfollow > 0; }

// The "aim arm:" line (tag GTA4Arm), printed at the first read and on every change of the row, the source or a value.
inline int FormatLine(char* out, size_t n, int row, bool arm_on, const Resolved& r) {
  return std::snprintf(out, n,
                       "aim arm: VR menu AIM ARM %d (%s), RDR1 arm IK %s; hookb %d how %d when %d wfollow %d from %s "
                       "(hot: re-read every 500 ms, no restart)",
                       ClampRow(row), RowName(row), arm_on ? "on" : "off", r.v.hookb, r.v.how, r.v.when, r.v.wfollow,
                       SrcName(r.src));
}

}  // namespace gta4_vr_aimarm
