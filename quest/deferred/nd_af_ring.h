// R7 v2 A-full: the ring constants and window placement arithmetic, std-only (no Vulkan types),
// shared by nd_af_layout.h (S5 / S7, needs Vulkan) and nd_af_runs_plan.h (S9 worker placement,
// std only). Split out of nd_af_layout.h in S10 so that nd_af_runs_plan.h compiles on its own.
//
// Header-only, no namespace of its own, no includes besides <cstdint>: included at global scope
// (quest_xr.cpp through nd_af_layout.h, host tests) and inside rex::graphics::gta4_native
// (nd_af_window.inc / nd_af_runs.inc, graphics_system.cpp, where <cstdint> is already included).
//
// The record window ring: kNdAfRingSegments-many segments (the worker constant ring's segment
// count, kWorkerRingSegments in graphics_system.cpp: a segment is rewritten six frames later,
// after the recorder waited for the GPU past it), each kNdAfRingSegmentBytes = 4 MiB of window
// starts plus a 64 KiB tail, so a window opened anywhere below 4 MiB ends inside its own segment.
// Windows start at multiples of 64. A window is the descriptor range of binding 0 of the nd set
// (65536 bytes):
//   [0, 4096) the head's vertex bank, [4096, 4112) header uvec4 {nwin - 1, 0, 0, 0},
//   [4112 + q * R * 16, ...) record q (nd_spirv_member.h).
#pragma once

#include <cstdint>

constexpr uint32_t kNdAfRingWindowBytes = 65536;        // = kNdAfWindowBytes (nd_spirv_member.h)
constexpr uint32_t kNdAfRingHeaderOffset = 4096;        // = kNdAfWindowOffset
constexpr uint32_t kNdAfRingAlign = 64;
constexpr uint64_t kNdAfRingStartBytes = 4ull << 20;    // window starts per segment
constexpr uint64_t kNdAfRingSegmentBytes = kNdAfRingStartBytes + kNdAfRingWindowBytes;
constexpr uint32_t kNdAfRingSegments = 6;               // = kWorkerRingSegments (GS hook asserts)

constexpr uint64_t NdAfRingBytes(uint32_t segments) { return uint64_t(segments) * kNdAfRingSegmentBytes; }
constexpr uint64_t NdAfRingSegmentBase(uint32_t segment) {
  return uint64_t(segment) * kNdAfRingSegmentBytes;
}
// The next window start at or after `cursor` (bytes from the segment base), or UINT64_MAX when
// the segment has no room left (the frame's remaining runs draw the old path).
constexpr uint64_t NdAfRingWindowStart(uint64_t cursor) {
  const uint64_t start = (cursor + kNdAfRingAlign - 1) & ~uint64_t(kNdAfRingAlign - 1);
  return start < kNdAfRingStartBytes ? start : UINT64_MAX;
}
