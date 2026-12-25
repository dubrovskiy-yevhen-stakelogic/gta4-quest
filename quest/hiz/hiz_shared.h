// HIZ CENSUS: the renderer <-> title channel. Defined in librexruntime (quest/xr/quest_xr.cpp includes
// quest/hiz/hiz_xr.inc, both platforms), which both libmain (the title hook, quest/hiz/hiz_title.inc) and the
// renderer plugin (quest/hiz/hiz_rec.inc) link. Nothing runs while the period is 0 (gta4_quest_hiz_census 0, the
// default).
#pragma once

#include <cstdint>

#include "hiz_cull.h"  // (includes hiz_logic.h) HIZ CULL: CullDepth, the pass schedule, the trip

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {
// Title thread, once per present: the census period (quest_hiz::PeriodOf of the cvar; 0 = off).
QUEST_XR_EXPORT void HizWant(uint32_t period);
// Any thread: one relaxed load.
QUEST_XR_EXPORT uint32_t HizPeriod();
// Title thread, once per present: the trip cvars (ms; 0 = default, quest_hiz::TripOf). Renderer: read them.
QUEST_XR_EXPORT void HizTripWant(uint32_t once_ms, uint32_t slow_ms);
QUEST_XR_EXPORT void HizTripCvars(uint32_t* once_ms, uint32_t* slow_ms);
// Recorder thread (the slot's fence): one frame's level 0 of both eyes (copied into an 8-frame ring by tag).
QUEST_XR_EXPORT void HizPublish(const quest_hiz::DepthFrame& frame);
// Title thread: the frame published with exactly this tag (false: none / overwritten).
QUEST_XR_EXPORT bool HizCopy(uint32_t tag, quest_hiz::DepthFrame* out);
// Recorder thread: a sampled frame engaged (true) or refused (reason quest_hiz::Refusal); the pass' GPU time; a trip.
QUEST_XR_EXPORT void HizRecNote(bool engaged, uint32_t refusal);
QUEST_XR_EXPORT void HizRecGpu(uint64_t ns);
QUEST_XR_EXPORT void HizRecTripped();
// Title thread (the census line): the renderer's counters since the last call (reset).
QUEST_XR_EXPORT void HizRecStats(quest_hiz::RecStats* out);

// HIZ CULL (gta4_quest_hiz_cull, default 0). Title thread, once per present: the pass word (0 off;
// quest_hiz_cull::kPassOn | pass flags) and the trip limit (us; 0 = default). Any thread: relaxed loads.
QUEST_XR_EXPORT void HizCullWant(uint32_t pass);
QUEST_XR_EXPORT uint32_t HizCullPass();
QUEST_XR_EXPORT void HizCullTripWant(uint32_t once_us);
QUEST_XR_EXPORT uint32_t HizCullTripUs();
// Recorder thread (the slot's fence): one frame's two-channel level 0 (the eyes in frame.eyes).
QUEST_XR_EXPORT void HizCullPublish(const quest_hiz_cull::CullDepth& frame);
// Title thread: the oldest published frame with seq > after_seq (false: none).
QUEST_XR_EXPORT bool HizCullCopyNewer(uint32_t after_seq, quest_hiz_cull::CullDepth* out);
// Recorder thread: engaged / refused (quest_hiz::Refusal), the pass' GPU time, the trip. Title: the stats (reset).
QUEST_XR_EXPORT void HizCullRecNote(bool engaged, uint32_t refusal);
QUEST_XR_EXPORT void HizCullRecGpu(uint64_t ns);
QUEST_XR_EXPORT void HizCullRecTripped();
QUEST_XR_EXPORT void HizCullRecStats(quest_hiz::RecStats* out);
}  // namespace quest_xr
