// Vr-sw-live item 3: what the VR menu's SPACEWARP row and the FPS counter's XR line show about AppSW, like RDR1
// runtime/GraphicsMenu.h:335-351 (the FRAME RATE row " - 36 SPACEWARP" / " - SPACEWARP IDLE", the SPACEWARP row " -
// UNSUPPORTED" / " - <issue>" e.g.
// "GPU OVER BUDGET"). The XR thread computes the state once per XR frame (Status) and publishes it on change
// (menu::SetSpaceWarpState); the menu appends RowSuffix to the row and FpsTag to the "XR .. HZ NEW ../S" line, so
// the player sees AppSW live as "XR 36 HZ NEW 33/S SW". std only; host test quest/xr/tests/xr_sw_state_tests.cpp
// (run_xr_sw_state_tests.sh).
#pragma once

#include <cstdint>

namespace quest_sws {

enum State : int {
  kStOff = 0,          // AppSW not running (row OFF at launch, no prop)
  kStLive = 1,         // space-warp info chained within the last kRecentFrames XR frames: the runtime's 36 Hz loop
  kStIdle = 2,         // AppSW running, no info chained now (no pair written yet, menu up, loading)
  kStOverBudget = 3,   // the cadence guard withholds the info (debug.gta4.xr_appsw_guard 1 only)
  kStUnsupported = 4,  // the row is ON, XR_FB_space_warp not offered by the runtime
  kStProp = 5,         // debug.gta4.xr_appsw set at launch: the prop governs AppSW, not the row
  kStRefused = 6,      // the row is ON but P2 did not start (xr_g3 2 / 3, setup refused)
  kStTripped = 7,      // P2 tripped (MV pass failures / GPU): the zero-MV probe runs instead
  kStCount = 8,
};
constexpr uint32_t kRecentFrames = 36;  // 1 s at 36 Hz: an info frame keeps "live" through the repeats between pairs

struct StatusIn {
  int row = 0;                  // the SPACEWARP row (quest_sw::RowMode: 0 OFF, 1 ON, 2 ON RDR1); live since item 4
  bool prop = false;            // debug.gta4.xr_appsw was set at launch
  bool unsupported = false;     // the extension was wanted but not offered
  bool appsw = false;           // AppSW runs on the XR thread (mode 1 / 2 live)
  bool tripped = false;         // P2 tripped
  bool guard_suspended = false; // the guard withholds the info now
  uint32_t since_info = ~0u;    // XR frames since info was last chained (~0u: never)
  bool gate = true;             // vr-sw-live item 4: the row's XR-side gates are open (closed while warming up)
  bool arm_failed = false;      // vr-sw-live item 4: the live arm was refused
};
inline State Status(const StatusIn& in) {
  if (in.prop) return kStProp;
  if (in.row == 0) return kStOff;
  if (in.unsupported) return kStUnsupported;
  if (in.arm_failed || !in.appsw) return kStRefused;
  if (in.tripped) return kStTripped;
  if (!in.gate) return kStIdle;  // (item 4: ON, armed, the warm-up pairs not yet through)
  if (in.guard_suspended) return kStOverBudget;
  if (in.since_info < kRecentFrames) return kStLive;
  return kStIdle;
}
// The suffix of the SPACEWARP row ("" = none).
inline const char* RowSuffix(int st) {
  switch (st) {
    case kStLive: return " - 36 SPACEWARP";
    case kStIdle: return " - SPACEWARP IDLE";
    case kStOverBudget: return " - GPU OVER BUDGET";
    case kStUnsupported: return " - UNSUPPORTED";
    case kStProp: return " - PROP";
    case kStRefused: return " - REFUSED";
    case kStTripped: return " - ZERO MV";
    default: return "";
  }
}
// The tail of the FPS counter's XR line ("" = none). With the prop the info decides (the bench tools set it).
inline const char* FpsTag(int st, uint32_t since_info) {
  if (st == kStProp) return since_info < kRecentFrames ? "  SW" : "";
  switch (st) {
    case kStLive: return "  SW";
    case kStIdle: return "  SW IDLE";
    case kStOverBudget: return "  SW SUSP";
    case kStTripped: return "  SW0";
    default: return "";
  }
}
inline const char* StateName(int st) {
  static const char* const kNames[kStCount] = {"off",  "live",    "idle",   "over-budget",
                                               "unsupported", "prop", "refused", "tripped"};
  return st >= 0 && st < kStCount ? kNames[st] : "?";
}

}  // namespace quest_sws
