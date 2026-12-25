// Vr-sw-live item 4: the VR menu row SPACEWARP switched LIVE like RDR1 (runtime/XrHarness.cpp:528
// spaceWarpControl.configure(requested.spaceWarp) every XR frame; SpaceWarp.h:1283-1287 the motion-vector / depth
// swapchains made on the first active frame and kept). std only; host test quest/xr/tests/xr_sw_live_tests.cpp
// (run_xr_sw_live_tests.sh).
//
// The controller (XR thread, once per XR frame after xrEndFrame: the frame boundary) acts only when the row governs
// AppSW (M29Launch::sw_controlled: debug.gta4.xr_appsw and debug.gta4.pace EMPTY, xr_g3 not 2 / 3, XR_FB_space_warp
// offered - then the extension is always enabled). A bench that sets those props keeps today's launch-latched
// behaviour exactly (controlled = false: no action, every gate open).
//   * arm      (the first ON of a session that launched OFF): the P2 config, the lock pacer, the stage ring, the MV /
//              depth swapchains + the P2 pipeline - the launch path's own calls, run at the frame boundary. Kept for
//              the session (RDR1 keeps its swapchains). A row ON at launch is armed at launch (today's path).
//   * activate (ON): the game-side recorder hooks (g_appsw_p2 / g_appsw_rec) at once; the XR-side gates (MV pass,
//              MV / depth prefetch, the space-warp info chain, the pacer's lock 36) after kWarmPairs new pairs, so
//              no pass reads a slot recorded while the hooks were off.
//   * deactivate (OFF): every gate closes at once (no info chained: the runtime returns to 72 Hz), the pacer goes idle
//              (why "sw-off"), the slot records are dropped. The two colour chains (xr_chains_logic.h) stay: the
//              withdrawal of the info is exactly the moment the runtime can hold the single chain.
#pragma once

#include <cstdint>

namespace quest_swl {

constexpr uint32_t kWarmPairs = 3;  // new pairs after an activate before the XR-side gates open

enum Action : int { kNone = 0, kArm = 1, kActivate = 2, kDeactivate = 3 };

struct Ctl {
  bool controlled = false;  // the row governs AppSW
  bool armed = false;       // the P2 / pacer objects exist (launch ON, or the first ON)
  bool failed = false;      // the arm was refused / failed (never retried this session)
  bool active = false;      // the row is ON and its gates open (after the warm-up)
  uint32_t warm = 0;        // new pairs since the last activate
  uint32_t arms = 0, ons = 0, offs = 0;
};

// One step at the frame boundary. want: the row is ON / ON RDR1 now.
inline Action Step(const Ctl& c, bool want) {
  if (!c.controlled || c.failed) return kNone;
  if (want && !c.active) return c.armed ? kActivate : kArm;
  if (!want && c.active) return kDeactivate;
  return kNone;
}
// The bookkeeping of an action (the caller did the work; ok = the arm succeeded).
inline void Applied(Ctl& c, Action a, bool ok = true) {
  switch (a) {
    case kArm:
      ++c.arms;
      if (!ok) {
        c.failed = true;
        return;
      }
      c.armed = true;
      [[fallthrough]];
    case kActivate:
      c.active = true;
      c.warm = 0;
      ++c.ons;
      break;
    case kDeactivate:
      c.active = false;
      c.warm = 0;
      ++c.offs;
      break;
    default:
      break;
  }
}
// A launch ON that armed at launch: active, warm (the gates open from the first frame, as today).
inline void ArmedAtLaunch(Ctl& c) {
  c.armed = c.active = true;
  c.warm = kWarmPairs;
}
inline void NoteNewPair(Ctl& c) {
  if (c.active && c.warm < kWarmPairs) ++c.warm;
}
// The XR-side gates: always open when the row does not govern (today), else active and warm.
inline bool GateOpen(const Ctl& c) { return !c.controlled || (c.active && c.warm >= kWarmPairs); }
// The game-side recorder hooks (g_appsw_p2 / g_appsw_rec) follow `active` (no warm-up: they feed the warm-up).
inline bool HooksOn(const Ctl& c) { return !c.controlled || c.active; }

// What stays as it was at launch when the row moves live (the row's text, quest_menu.cpp): a bit set.
//   kLatchDepth: the XR-2 submit depth (xr_inflight, latched at ring creation) - launched OFF and ON now: 1 deep (the
//                fence_ path) instead of AppSW's 2 records; launched ON and OFF now: still 2 records;
//   kLatchRdr1:  the RDR1 parts of ON RDR1 (submit-time latch, view-ahead from the chain, actor / vehicle MVs) follow
//                the launch row: ON <-> ON RDR1, OFF -> ON RDR1, and ON RDR1 -> OFF keeps them;
//   kLatchKept:  the row is OFF now and the launch parts above are still in place (OFF after a launch ON).
//   kLatchHold:  withdraw KEEP (below) and the row OFF after an info went out: the info stays chained as a FRAME_SKIP
//                hold, the runtime stays at 36 Hz without synthesis until a restart.
enum Latch : int { kLatchNone = 0, kLatchDepth = 1, kLatchRdr1 = 2, kLatchKept = 4, kLatchHold = 8 };
inline int LatchNote(bool controlled, int launch_row, int row_now) {
  if (!controlled || row_now == launch_row) return kLatchNone;
  if (row_now == 0) return kLatchKept | kLatchDepth | (launch_row == 2 ? kLatchRdr1 : 0);
  int n = kLatchNone;
  if (launch_row == 0) n |= kLatchDepth;
  if ((launch_row == 2) != (row_now == 2)) n |= kLatchRdr1;
  return n;
}
inline const char* LatchText(int note) {
  if (note & kLatchHold) return " (36 HZ NO WARP: RESTART FOR 72 HZ)";
  switch (note) {
    case kLatchDepth: return " (XR DEPTH 2: RESTART)";
    case kLatchRdr1: return " (RDR1 PARTS: RESTART)";
    case kLatchDepth | kLatchRdr1: return " (XR DEPTH 2 + RDR1 PARTS: RESTART)";
    case kLatchKept | kLatchDepth: return " (XR DEPTH 2 KEPT TO RESTART)";
    case kLatchKept | kLatchDepth | kLatchRdr1: return " (XR DEPTH 2 + RDR1 PARTS KEPT TO RESTART)";
    default: return "";
  }
}

// ---- the WITHDRAW path (two chains + guard 1 froze ~1 min in, the runtime held the images of BOTH colour chains; guard off, one chain: no freeze) ----
// What RDR1 does when it stops producing AppSW info (native/src/runtime):
//   * guard suspended (XrHarness.cpp:686 chain = !overBudget; :699 if (chain) ... layers[i].next = &x): NO info on the
//     projection views - RDR1 DOES withdraw it - and its producer stops (SpaceWarp.h:1029 !producing(): no depth / MV
//     work, history dropped), LOCK 36 stays forced (lockForced);
//   * OFF (XrHarness.cpp:528 configure(0)): no info at once, producer off, lock released;
//   * menu open: nothing changes - the menu is a quad layer, the pairs keep their info (no menu detach anywhere);
//   * a pair re-submitted (no new pair for any time): the info stays chained, skip bit by policy 1, identity delta
//     (699-706) - no time limit; only a pair without a valid warp source (no depth / history) goes without info.
// Ours before this (AppswAttach + guard): the info is withdrawn after 1 s of the menu, after 1 s without a new MV write
// (repeats, pacer holds), on noscene and while the guard is suspended - and the MV / depth producer KEPT running while
// the info was withheld (written 5.2/s 's suspension: MV / depth images released that no layer ever names). The policy
// (debug.gta4.xr_appsw_withdraw, read 1 Hz):
//   0 / empty = RDR1: no menu detach, no stale-write detach (a held pair keeps its info like RDR1's re-submit), noscene
//               still detaches (RDR1: no warp source); guard suspended / row OFF = info withdrawn AND the producer
//               stopped (no MV pass, no MV / depth acquire / release);
//   1 = KEEP:   as 0, but once info went out this session it is never dropped: every XR frame that would have none
//               (guard, noscene, row OFF, the warm-up) chains the last info again with FRAME_SKIP_BIT and an identity
//               delta (the runtime keeps its half-rate loop and does not extrapolate; a live OFF then means 36 Hz
//               without synthesis until a restart);
//   2 = earlier:    today's path before this change (menu / stale / noscene detach, producer runs while withheld) - the
//               control arm.
enum Withdraw : int { kWithdrawRdr1 = 0, kWithdrawKeep = 1, kWithdrawM50 = 2 };
inline int ParseWithdraw(const char* text) {
  if (text && text[0] == '1' && !text[1]) return kWithdrawKeep;
  if (text && text[0] == '2' && !text[1]) return kWithdrawM50;
  return kWithdrawRdr1;
}
inline const char* WithdrawName(int w) {
  return w == kWithdrawKeep ? "keep (FRAME_SKIP hold)" : w == kWithdrawM50 ? "m50 (old)" : "rdr1";
}
// AppswAttach's detach causes under the policy.
inline bool MenuDetaches(int w) { return w == kWithdrawM50; }
inline bool StaleDetaches(int w) { return w == kWithdrawM50; }
// The MV / depth producer runs this pair (RDR1 producing() = active && !overBudget).
inline bool Producing(int w, bool gate, bool guard_withheld) { return gate && (w == kWithdrawM50 || !guard_withheld); }
// The info of one XR frame: the normal path's own (attached), a FRAME_SKIP hold of the last info, or none.
enum Info : int { kInfoNone = 0, kInfoNew = 1, kInfoHold = 2 };
inline int InfoPlan(int w, bool attached, bool info_valid) {
  if (attached) return kInfoNew;
  return w == kWithdrawKeep && info_valid ? kInfoHold : kInfoNone;
}

}  // namespace quest_swl
