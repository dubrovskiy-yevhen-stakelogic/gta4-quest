// D2 "xr-hgate" Stage B: the calls between the host gate (quest/xr/xr_hgate.inc, quest_xr.cpp) and the tape chunks
// (quest/stereo/hg_split.inc, stereo_tape.cpp). Both TUs are rexui's; nothing of the renderer includes this header.
// Implemented in stereo_tape.cpp (no-op stubs off Android).
//
// debug.gta4.xr_hgate unset: the gate never calls HgTapeConfig, the tape stays unlatched (PlayChunk / the W hooks do one
// relaxed load each, nothing else) and the hook is not installed.
#pragma once

#include <cstdint>

#include "hg_split_logic.h"

namespace quest_stereo {

// The host gate's Stage B config for the tape (the pump / the hook; relaxed stores, no lock): mode 2 / 3 / 4 cuts the
// eligible frames, anything else (0 / -1: Stage A modes, sham, a trip, the disarm) cuts nothing from the next frame
// on. The first call latches the tape's chunk path for the process (PlayChunk then looks the target up). chunk_us /
// kmax: debug.gta4.xr_hgate_us / _kmax. b2: debug.gta4.xr_hgate_b2's accepted bits (B2: 0x1 the log-only diagnostics
// of hg_split_logic.h B2Diag; the gate refuses every other bit). Applies at the next frame's begin.
void HgTapeConfig(int mode, int64_t chunk_us, int kmax, uint32_t b2) noexcept;
// The device facts (HgInstall): the recorder queue family (the aux pools), the timestamp period (ns per tick).
void HgTapeDevice(uint32_t queue_family, double timestamp_period_ns) noexcept;
// The submit hook (any thread; GtaVkPlay for the M1 tail, the recorder after the drain on the sync path): the sealed
// chunk list of the logical frame command buffer `frame_cb` (the aux primaries, ended, in submission order a1 ..),
// taken (cleared). 0: the frame was not cut. Every cut frame MUST be submitted with its list (the hook does it in every
// mode, also tripped / disarmed / foreign: the plain expansion).
uint32_t HgTakeChunks(uint64_t frame_cb, uint64_t* out, uint32_t max) noexcept;
// Whether a sealed list waits for its submit (the hook's test while it is not armed). One relaxed load.
bool HgChunksPending() noexcept;
// The hook saw a recorder frame submit it could not gate (foreign shape): the tape stops cutting for a while.
void HgTapeNoteForeign() noexcept;
// The 5 s line (the pump): the tape's counters since the last call.
void HgTapeTakeStats(quest_hgs::TapeStats* out) noexcept;
// BeforeDestroyDevice after the idle wait (HgDeviceDestroyed): the aux pools and the census query pools destroyed.
void HgTapeDeviceGone() noexcept;

}  // namespace quest_stereo
