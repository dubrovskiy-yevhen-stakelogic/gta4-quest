// Instrumentation (implementation quest/xr/xr_m61.inc, the renderer's side quest/m61/m61.inc, pure logic
// quest/m61/m61_logic.h, report quest/tools/m61/m61_report.py): the exported calls of the cross-thread state (frame
// ring, windows, the guest poll, GtaVkPlay frames, the probe, the device wrappers).
// Reached by graphics_system.cpp through quest/cpu/atlas_split.h (no pinned GS line moves), by the hooks (HK / FW) and the stereo
// tape directly. No Vulkan types. Every call is noexcept and gated inside: with gta4_quest_m61 0 each is one relaxed load
// and a return (the renderer's call sites carry no branch: PGO, quest/xr/quest_dtrace.h).
#pragma once

#include <cstdint>

#ifndef QUEST_XR_EXPORT
#if defined(_MSC_VER)
#define QUEST_XR_EXPORT  // (host tests: quest/cpu/atlas_split.h includes this header)
#else
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif
#endif

#include "../m61/m61_logic.h"  // quest_m61::Stage / PlayAcc / the walk kinds (pure, no Vulkan)

namespace quest_xr {

// Recorder (quest/m61/m61.inc QuestM61RecStart), when the latched gta4_quest_m61 / gta4_quest_m61_probe /
// gta4_quest_cpu_buckets_clock change: the bits every call tests; a probe value that becomes non-zero (bit 512 set)
// starts one probe run; clock = the effective scope clock bits (m61-self clk=).
QUEST_XR_EXPORT void M61SetBits(uint32_t bits, uint32_t probe_n, uint32_t clock) noexcept;
QUEST_XR_EXPORT uint32_t M61BitsNow() noexcept;
// Game render thread (= the title thread), the guest Present hook (HK), with the frame's submitted_frame.
QUEST_XR_EXPORT void M61GuestPresent(uint32_t frame) noexcept;
// A stage stamp of `frame` (quest_m61::Stage: the worker's 3 / 4 / 5 and SignalGuestFrameComplete's 15).
QUEST_XR_EXPORT void M61Stamp(uint32_t stage, uint32_t frame) noexcept;
// Recorder: the job of `frame` taken (stage 6; the thread's current frame from here to M61RecEnd).
QUEST_XR_EXPORT void M61RecStart(uint32_t frame) noexcept;
// Recorder: a stage of its current frame (stage 11 from the stereo tape's EndFrameImpl). Returns that frame (0: none
// or every bit off): the stereo tape tags the frame's GtaVkPlay accumulator with it.
QUEST_XR_EXPORT uint32_t M61RecStamp(uint32_t stage) noexcept;
// Recorder, CompleteNativeFrameSlot: phase 0 = the slot fence wait begins, 1 = it passed.
QUEST_XR_EXPORT void M61Fence(uint32_t phase, uint32_t slot) noexcept;
// PP-1 (quest/pp/pp.inc): the renderer's pre-fence pass, called by M61Fence on the recorder thread only (both phases,
// before the bit test) with ctx; null fn = none. Set once by the renderer's first P1 fill.
QUEST_XR_EXPORT void M61SetPrePass(void (*fn)(void* ctx, uint32_t phase, uint32_t slot) noexcept, void* ctx) noexcept;
// Recorder, end of the job (stage 12) with the frame's class (quest_atlas_split::Class); finalises frame F-4 and, every
// 300 recorder frames, logs the window. Returns the window index when a window closed now, else 0.
QUEST_XR_EXPORT uint32_t M61RecEnd(uint8_t cls) noexcept;
// The guest's frame-complete poll (android_frame_wait_hook.cpp, sub_82A46D70) with the pending count it returns.
QUEST_XR_EXPORT void M61GuestFramePoll(uint32_t pending) noexcept;
// The lockstep pacer's gate in the camera hook (xr_pace.inc PaceGate, pace_point 0; the update thread): EVERY pass, with
// the ns it waited for a grid publication (0: a late / stale pass) and the guest's big-endian GET_FRAME_COUNT word of
// the pass's game frame (the camera hook's guest address; read only with bits 1 / 4 on). Paired by game frame with the
// guest Presents (quest_m61::PgRing / PgPair, round 4): the bound rule's p_gate and the title line's ugate of the
// Present that shows that frame.
QUEST_XR_EXPORT void M61PaceWait(int64_t ns, const void* game_frame_be) noexcept;
// GtaVkPlay (the M1 tail) or the recorder (synchronous end): one frame's play accumulator (PlayAcc::frame).
QUEST_XR_EXPORT void M61PlayFrame(const quest_m61::PlayAcc& acc) noexcept;
// Recorder, the stereo tape's frame end: FCmd records, blob bytes, calls, tape entries / bytes of the frame.
QUEST_XR_EXPORT void M61FcmdFrame(uint64_t fcmd, uint64_t blob, uint64_t calls, uint64_t tape,
                                  uint64_t tape_bytes) noexcept;

}  // namespace quest_xr
