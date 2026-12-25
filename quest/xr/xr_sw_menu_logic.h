// The VR menu row SPACEWARP (LOCK 36) with a third value, ON RDR1 = RDR1's AppSW pose scheme on top of ON. std only
// (host test quest/xr/tests/xr_sw_menu_tests.cpp, run by run_xr_appsw_actors_tests.sh).
//
// The row (quest_menu.cpp "spacewarp", launch-only, RESTART): 0 OFF (default, today), 1 ON (today's ON: lock 36 =
// debug.gta4.pace 2 + P2 = debug.gta4.xr_appsw 2, each only while its prop is EMPTY), 2 ON RDR1 = ON plus, each only
// while its own prop is EMPTY (a set prop wins, "0" too: the bench tools keep full control):
//   * the submit-time in-flight latch (D1, debug.gta4.xr_latch_submit 1) - RDR1 runtime/StereoMailbox.cpp:590-640 (a
//     pair is latchable once its copy is SUBMITTED, the compositor waits for the GPU), so a pair is shown for the XR
//     frame it was rendered for one pair earlier than through the fence-ready (kReady) path;
//   * the view-ahead A from the chain (LOCK PREDICTION treated as AUTO; with D1 live AUTO = the submit chain, xr-pace
//     "src submit") - RDR1 runtime/XrHarness.cpp:634-645 view-ahead = the latch depth: render for the XR frame that SHOWS
//     the pair, not a fixed 139 ms;
//   * (vr-sw-live: FRAME_SKIP on a re-submitted pair is no longer an ON RDR1 extra - ON has it too, RowSkip)
//   * actor / vehicle rigid motion vectors (debug.gta4.xr_appsw_actors 1, xr_appsw_actors_logic.h) - RDR1
//     runtime/SpaceWarpActors.h:1-25.
// The cadence guard (RDR1 SpaceWarpMath.h CadenceGuard, xr_appsw_logic.h AppswCadenceGuard) is OFF under ON and ON RDR1
// alike, as in RDR1 (debug.gta4.xr_appsw_guard 1 turns it on).
// The RDR1 extras need the lock + P2 to be live: under a bench's debug.gta4.pace 0 / xr_appsw 0 they do nothing.
#pragma once

#include <cstdio>
#include <cstring>

namespace quest_sw {

constexpr int kRowOff = 0, kRowOn = 1, kRowRdr1 = 2;

// The saved row (SavedAtLaunch "spacewarp"; garbage -> OFF).
inline int RowMode(int saved) { return saved == kRowOn || saved == kRowRdr1 ? saved : kRowOff; }
// The lock / P2 part of the row (ON and ON RDR1 both).
inline bool RowLock(int saved) { return RowMode(saved) != kRowOff; }
// ON RDR1 and the lock + P2 resolved live (appsw_mode = M29L().appsw.mode after its resolve: 2 = P2).
inline bool Rdr1Live(int saved, int appsw_mode) { return RowMode(saved) == kRowRdr1 && appsw_mode == 2; }

// A prop's effective text: the prop when set (any value), else `fallback` under ON RDR1 live, else empty. Returns the
// length (> 0 = "set"), like __system_property_get. out has PROP_VALUE_MAX (92) bytes.
inline int PropOrRdr1(const char* prop, bool rdr1_live, const char* fallback, char* out, size_t out_size) {
  if (!out || !out_size) return 0;
  out[0] = 0;
  if (prop && prop[0]) {
    std::snprintf(out, out_size, "%s", prop);
  } else if (rdr1_live && fallback) {
    std::snprintf(out, out_size, "%s", fallback);
  }
  return int(std::strlen(out));
}
// The LOCK PREDICTION row index the pacer uses: AUTO (1) under ON RDR1 live (the prop debug.gta4.pace_ahead_ms still
// wins: PaceResolveAheadMs looks at it first), else the row as saved.
inline int AheadMenuRow(int menu_row, bool rdr1_live) { return rdr1_live ? 1 : menu_row; }

// (vr-sw-live): the FRAME_SKIP policy under the row. RDR1's skip policy 1 (SpaceWarp.h skip_{1},
// debug.rdrvr.spacewarp.skip default 1; XrHarness.cpp: skip = w.skip || (resubmit && policy 1), identity
// appSpaceDeltaPose on a re-submit) is its DEFAULT, not an extra: ON and ON RDR1 both carry the bit on repeats while
// debug.gta4.xr_appsw_skip is empty (a set prop wins, "0" too). Row OFF (the benches' own debug.gta4.xr_appsw 2): the
// parsed value (mode 2 default 0) exactly as before.
inline int RowSkip(int saved, int appsw_mode, bool skip_set, int parsed_skip) {
  return (!skip_set && RowLock(saved) && appsw_mode == 2) ? 1 : parsed_skip;
}

// RDR1 values of the extras (the props' texts).
constexpr const char* kLatchSubmit = "1";  // D1 mode 1
constexpr const char* kSkip = "1";         // xr_appsw_skip 1: FRAME_SKIP on repeats (RDR1 policy 1)
constexpr const char* kActors = "1";       // xr_appsw_actors 1: vehicles + peds rigid MVs

inline const char* RowName(int saved) {
  switch (RowMode(saved)) {
    case kRowOn: return "ON";
    case kRowRdr1: return "ON RDR1";
    default: return "OFF";
  }
}

}  // namespace quest_sw
