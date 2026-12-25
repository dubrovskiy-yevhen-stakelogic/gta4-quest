#pragma once
// The VR menu row PAIR DELIVERY (quest_menu.cpp key "pair_rule") resolved against its two debug props. Pure logic, std
// only; host-tested in quest/xr/tests/xr_pace_tests.cpp (take part + line) and xr_hgate_tests.cpp (gate part, the
// pump's hot text).
//
//   row 0 STRICT             today's rule: debug.gta4.xr_pace_take empty (= 0, exact), no host gate.
//   row 1 EARLY PAIR         take mode 4 (near+pdp, the early rescue of a ready pair instead of a repeat) while
//                            debug.gta4.xr_pace_take is EMPTY. Hot (the pacer re-reads the take at 1 Hz).
//   row 2 EARLY PAIR + GATE row 1 + the host gate mode 2 (D2 Stage B) while debug.gta4.xr_hgate is EMPTY. The gate's
//                            presence is latched at device creation (xr_hgate.inc HgReadLaunch), so this part is
//                            launch-only (the row is flagged RESTART).
// A SET prop always wins, "0" too (as LOCK PREDICTION / SPACEWARP). The row is meaningful only under the lock (pace
// launch mode 2: SPACEWARP ON or debug.gta4.pace 2); with the lock off the menu value is ignored (source kSrcLockOff) and
// nothing changes. Row 0 with empty props resolves to exactly today's texts ("" / ""), source kSrcDefault.
#include <algorithm>
#include <cstddef>
#include <cstdio>

namespace quest_pair {

enum Row : int { kStrict = 0, kEarly = 1, kEarlyGate = 2, kInOrder = 3 };
constexpr int kRows = 4;
// Where the active value came from (the "pair rule:" line).
enum Src : int { kSrcDefault = 0, kSrcProp = 1, kSrcMenu = 2, kSrcLockOff = 3 };

constexpr const char* kTakeMenuText = "4";  // = kPaceTakeNearPdp (xr_pace_logic.h PaceParseTake)
// Q3S: row 3 IN ORDER = take mode 8 (kPaceTakeInOrder: the oldest ready pair inside +-1.5 periods of its target, no
// pair dropped for a newer one); hot like EARLY PAIR, no gate part.
constexpr const char* kTakeInOrderText = "8";
constexpr const char* kGateMenuText = "2";  // = quest_hg::kModeChunks (xr_hgate_logic.h ParseMode)

// A stored index as the menu shows it (quest_menu.cpp ValueLocked clamps to the options).
inline int ClampRow(int row) { return std::clamp(row, 0, kRows - 1); }
inline const char* RowName(int row) {
  static const char* const kNames[kRows] = {"STRICT", "EARLY PAIR", "EARLY PAIR + GATE", "IN ORDER"};
  return kNames[ClampRow(row)];
}
inline const char* SrcName(int src) {
  switch (src) {
    case kSrcProp: return "prop";
    case kSrcMenu: return "menu";
    case kSrcLockOff: return "default (menu ignored: lock off)";
    default: return "default";
  }
}

struct Resolved {
  const char* text;  // what the prop parser is given (the prop's own text, the menu's, or "")
  int src;
};

// debug.gta4.xr_pace_take: `prop` = the prop text ("" / nullptr = empty), `row` = the menu row, `lock` = pace launch mode
// 2. A set prop wins; an empty prop takes "4" for rows 1 / 2 under the lock, else "" (today).
inline Resolved ResolveTake(const char* prop, int row, bool lock) {
  if (prop && prop[0]) return {prop, kSrcProp};
  if (ClampRow(row) == kStrict) return {"", kSrcDefault};
  if (!lock) return {"", kSrcLockOff};
  return {ClampRow(row) == kInOrder ? kTakeInOrderText : kTakeMenuText, kSrcMenu};
}

// debug.gta4.xr_hgate at the launch latch: a set prop wins; an empty prop takes "2" for row 2 under the lock, else ""
// (today: no gate).
inline Resolved ResolveGate(const char* prop, int row, bool lock) {
  if (prop && prop[0]) return {prop, kSrcProp};
  if (ClampRow(row) != kEarlyGate) return {"", kSrcDefault};
  if (!lock) return {"", kSrcLockOff};
  return {kGateMenuText, kSrcMenu};
}

// The pump's 1 Hz re-read of an installed gate (xr_hgate.inc HgPumpLoop): a gate installed from the menu keeps the
// menu's mode while the prop stays empty (an empty prop would otherwise read as "unset" = pass-through); a set prop wins
// hot as before. Not from the menu: the prop text unchanged (today).
inline const char* GateHotText(const char* prop, bool from_menu) {
  if (prop && prop[0]) return prop;
  return from_menu ? kGateMenuText : (prop ? prop : "");
}

// the menu's "RESTART THE GAME" notice for this row: only a change that moves the gate part (into or out of row 2). 0
// <-> 1 is the take only and applies at once (PaceReadTake, 1 Hz): no notice.
inline bool RestartNeeded(int from, int to) {
  return (ClampRow(from) == kEarlyGate) != (ClampRow(to) == kEarlyGate);
}

// a row changed without a restart can leave a state the menu does not show: the gate stays as latched at launch while
// the take follows the row at once (launched with row 2, now 0 / 1: take 0 / 4 + gate 2; launched with row 0 / 1, now
// 2: take 4 without a gate). True when the gate that runs is not the one the row asks
// for. Compared on the rows' gate part (the row now vs the row the latch read), so a row-2 gate refused at launch (its
// usual guards) is not called mixed. A gate set by the prop (gate_src kSrcProp) is the prop's, never mixed; the lock is
// the launch's (fixed for the session).
//   launch_row: the row HgReadLaunch read (kStrict when the prop was set); gate_src: the latch's source (quest_pair::Src).
inline bool GateMixed(int row, int launch_row, bool lock, int gate_src) {
  if (gate_src == kSrcProp || !lock) return false;
  return (ClampRow(row) == kEarlyGate) != (ClampRow(launch_row) == kEarlyGate);
}

// The "pair rule:" line (tag GTA4XR): the row, the active take (mode, name, source) and the gate (mode or -1 = none,
// source; launch-only). `why` = "at launch" / "changed". A mixed state (GateMixed) gets a "MIXED" tail.
inline int FormatLine(char* out, size_t n, const char* why, int row, bool lock, int take_mode, const char* take_name,
                      int take_src, int gate_mode, int gate_src, int launch_row) {
  char gate[48];
  if (gate_mode >= 0) std::snprintf(gate, sizeof(gate), "%d", gate_mode);
  else std::snprintf(gate, sizeof(gate), "off");
  const bool mixed = GateMixed(row, launch_row, lock, gate_src);
  return std::snprintf(out, n,
                       "pair rule (%s): VR menu PAIR DELIVERY %d (%s), lock %s; take %d (%s) from %s; gate %s from %s "
                       "(launch latch: a menu change needs a restart)%s",
                       why ? why : "", ClampRow(row), RowName(row), lock ? "on" : "off", take_mode,
                       take_name ? take_name : "?", SrcName(take_src), gate, SrcName(gate_src),
                       mixed ? "; MIXED: the gate is still the launch's, not the row's - restart the game to compare" : "");
}

}  // namespace quest_pair
