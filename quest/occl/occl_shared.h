// OCCL 1224: the renderer <-> title channel. Defined in librexruntime (quest/xr/quest_xr.cpp includes
// occl_xr.inc, both platforms), which the title (occl_title.inc) and the renderer plugin (occl_rec.inc) link.
// Nothing runs while the mode is 0.
#pragma once

#include <cstdint>

#include "occl_logic.h"

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {
// Title, once per present: the live mode (0 off, 1 shadow, 2 hide) and the GPU trip (us, 0 = default). Any thread reads.
QUEST_XR_EXPORT void OcclWant(uint32_t mode, uint32_t trip_us);
QUEST_XR_EXPORT uint32_t OcclMode();
QUEST_XR_EXPORT uint32_t OcclTripUs();
// Recorder thread (the slot's fence): a free frame to fill, then its publication.
QUEST_XR_EXPORT quest_occl::TileFrame* OcclFree();
QUEST_XR_EXPORT void OcclPublish(quest_occl::TileFrame* frame);
// Title render thread: the newest published frame; valid until its next call (null: none).
QUEST_XR_EXPORT const quest_occl::TileFrame* OcclTake();
// Mode 1: the whole small depth of a sampled frame (copied); the title takes each once.
QUEST_XR_EXPORT void OcclTruthPublish(uint32_t tag, uint32_t w, uint32_t h, const quest_occl::IRect win[2],
                                      const float* left, const float* right);
QUEST_XR_EXPORT bool OcclTruthTake(quest_occl::TruthFrame* out);
// The current eye windows as fractions (quest_xr::EyeWindow of both eyes); false: whole eyes.
QUEST_XR_EXPORT bool OcclEyeWindows(float out[2][4]);
// Recorder: engaged / refused (quest_occl::RecRefusal), GPU time, trip. Title: the counters (reset; the trip stays).
QUEST_XR_EXPORT void OcclRecNote(bool engaged, uint32_t refusal);
QUEST_XR_EXPORT void OcclRecGpu(uint64_t ns);
QUEST_XR_EXPORT void OcclRecTripped();
QUEST_XR_EXPORT void OcclRecStats(quest_hiz::RecStats* out);
}  // namespace quest_xr
