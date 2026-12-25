// SDC visibility census: the renderer -> title channel of the previous frames' scene depth. Defined in librexruntime
// (quest/xr/quest_xr.cpp: quest/sdc/sdc_vis_xr.inc + sdc_vis_xr_exports.inc), which both libmain (the title hook) and
// the renderer plugin link.
//
// Source of the depth: the existing P2 diagnostics D2 readback (quest/xr/xr_appsw_depth2.inc; launch prop
// debug.gta4.xr_appsw_depth2 1 with P2 live = debug.gta4.pace 2 + debug.gta4.xr_appsw 2): its layer "b", the X2 copy
// "822" = the eye depth BEFORE the H3 forward pass (no glass, no particles), both eyes, at the MV size, raw reversed-Z
// (1 near, 0 far / sky). While the census wants it (SdcVisWant) D2 records every frame instead of only for a capture;
// at the slot's fence the layer is reduced to kSdcVisTiles^2 tiles per eye (the FARTHEST value of every source texel
// the tile touches) and published with the guest submitted-frame key of the frame it was drawn in.
// Limits (census only, not good enough to skip draws): D2's own downsample samples 2x2 of each ~3.4x3.4 source
// footprint (a gap thinner than that can be missed); 822 holds older frames outside the eye windows.
#pragma once

#include <cstdint>

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

inline constexpr int kSdcVisTiles = 64;

struct SdcVisFrame {
  uint32_t seq = 0;                // publication serial (0 = nothing published yet)
  uint32_t tag = 0;                // guest submitted-frame key (PresentCommand::submitted_frame) of the depth's frame
  uint32_t src_w = 0, src_h = 0;   // the readback layer's size
  uint32_t flags = 0;              // bit 0: the right eye is its own (twin) image, else the left again
  // per eye, row 0 = top: -(the smallest raw reversed-Z depth of the tile) = a key where larger is farther (sky 0)
  float far_key[2][kSdcVisTiles * kSdcVisTiles] = {};
};

// Title thread (once per present): the census is on / off. On: D2 records every frame (when its launch prop is set).
QUEST_XR_EXPORT void SdcVisWant(bool on);
// Recorder thread, at the Present, right before AppswRecRecord: the frame key of the frame being closed.
QUEST_XR_EXPORT void SdcVisTagFrame(uint32_t submitted_frame);
// Title thread: the newest publication serial (one relaxed load) and a copy of that frame (leaf mutex, ~33 KB).
QUEST_XR_EXPORT uint32_t SdcVisSeq();
QUEST_XR_EXPORT bool SdcVisCopy(SdcVisFrame* out);
// Title thread (the census line): frames published / readbacks without a usable opaque depth, since the last call.
QUEST_XR_EXPORT void SdcVisStats(uint32_t* published, uint32_t* unusable);

}  // namespace quest_xr

// ---- SR0 structure census (quest/sdc/sdc_sr0.h part A; gta4_quest_sdc bit 256): title hook -> lean capture ----------
// Both run on the title thread, in different libraries: the hook (libmain) tags the static model command it is about
// to run, the capture (renderer plugin) asks for the tag of each record it writes.
namespace quest_xr {
// Title thread, once per present: the census is on / off.
QUEST_XR_EXPORT void SdcStructWant(bool on);
QUEST_XR_EXPORT bool SdcStructOn();
// Title thread: a static model command begins (key = quest_sdc::KeyOf, never 0) / any model command ended.
QUEST_XR_EXPORT void SdcTagBegin(uint64_t key, uint32_t phase_slot);
QUEST_XR_EXPORT void SdcTagEnd();
// SR1 (gta4_quest_sdc bit 1024): the capture carries the item id of every static record to the recorder's shadow
// item table (quest/sdc/sdc_item.h). Title thread, once per present.
QUEST_XR_EXPORT void SdcItemWant(bool on);
QUEST_XR_EXPORT bool SdcItemOn();
// SR1 step 2a: the item bits of gta4_quest_sdc as the title latched them (1024 shadow table, 2048 / 4096 / 8192 the
// member proof memo, quest/sdc/sdc_memo.h); SdcItemOn() is "any of them" (the capture tags records for all).
QUEST_XR_EXPORT void SdcItemSetBits(uint32_t bits);
QUEST_XR_EXPORT uint32_t SdcItemBits();
// Title thread, inside a tagged command: a model walk begins (sub_828C4338: its ordinal inside the command counts
// calls, not draws, so a culled model does not shift the ids of the later ones) / a geometry is about to be drawn
// (sub_828C6620, its geometry index). The record ordinal restarts at each.
QUEST_XR_EXPORT void SdcTagModel();
QUEST_XR_EXPORT void SdcTagGeometry(uint32_t geometry);
// The capture, per record: 0 outside a static command; else the item id and the command's phase slot. The id is the
// command key mixed with (phase slot, model call ordinal, geometry index, record ordinal inside the geometry): stable
// when another model or geometry of the command is culled. Never 0; its low 6 bits are the phase slot.
QUEST_XR_EXPORT uint64_t SdcTagNext(uint32_t* phase_slot);
// SR3 slice 1 (quest/sr3/sr3_template.h; gta4_quest_rage_shadow bit 4, count only): the title hook arms a tap while
// a static model command runs; the capture writes into it what it interned for each record ([0] = records since the
// hook reset it, then quest_sr3::Field values). Title thread on both sides. Null = off.
QUEST_XR_EXPORT void Sr3TapArm(uint64_t* tap);
QUEST_XR_EXPORT uint64_t* Sr3TapGet();
}  // namespace quest_xr
