// The title side of the AppSW actor / vehicle rigid motion vectors (quest/xr/xr_appsw_actors_logic.h, the RDR1
// SpaceWarpActors.h port). The Scene->GBuffer phase hook (gta4_native_hooks.cpp sub_8267D528, title main thread, right
// after FrameCamera / FrameProjection of the same call) scans the vehicle / ped pools when AppswActorsWanted() and
// hands the set over with FrameActors; quest_xr keys it by the camera FIFO seq of that FrameCamera call, so the XR
// thread finds the set of each rendered pair by its record. Off (P2 not live, debug.gta4.xr_appsw_actors not 1 /
// SPACEWARP not ON RDR1, the camera FIFO off, tripped): AppswActorsWanted is one relaxed load and nothing is scanned.
#pragma once

#include "xr_appsw_actors_logic.h"

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

QUEST_XR_EXPORT bool AppswActorsWanted();
// Title thread, after FrameCamera of the same hook call (the FIFO seq it left). st: the scan's counters (the 5 s line).
QUEST_XR_EXPORT void FrameActors(const quest_actors::ActorSet& set, const quest_actors::ScanStats& st);

}  // namespace quest_xr
