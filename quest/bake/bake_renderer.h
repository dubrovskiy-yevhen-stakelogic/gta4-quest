// BAKE pilot / city (quest/bake/bake_renderer.cpp): the renderer side - the emitted-lamp manifest (step 2) and the
// streamed field set (quest/bake/bake_city.h).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "lamp_static_logic.h"  // STATIC LAMPS (Quest 3 port): the bake line's ls= tag (n5.inc), std only

namespace quest_bake {
uint32_t ManifestSeconds();  // gta4_quest_bake_manifest (0 = off)
// One emitted lamp pair of the D plan (vs = the contribution's c208..c219, family 1 ps4 2 ps5 3 ps6 4 ps9 5 cookie,
// cls 0 FAR 1 NEAR 2 LEFT; cam = the camera position c15, or nullptr).
void ManifestNote(uint32_t frame, const float vs[12][4], uint8_t family, uint8_t cls, const float* cam = nullptr);
// After a frame's notes: rewrites <files>/bake_lamps.txt every N s; returns a log line when it wrote ("" otherwise).
std::string ManifestFrameEnd(uint32_t frame, const float camera[3]);
// (step 4) gta4_quest_bake (0 off, 1 field, 3 field + aggregated specular; + 8 = the live field: 9 / 11) and its gain
// (gta4_quest_bake_gain_pct / 100)
uint32_t BakeMode();
// (STATIC LAMPS, quest/bake/lamp_static_logic.h) debug.gta4.lamp_static read once: -1 unset, 0 / 1 (BakeMode obeys it)
int LampStaticProp();
float BakeGain();
// (BAKE city) gta4_quest_bake_wgain: 1 = the frame gain follows the emitted intensity of the matched pairs (median of
// c219.w / baked w: the clock's lamp ramp), 0 = off
bool BakeWGain();
// ---- the field set (BAKE city). The source, chosen once per process at the first call with the bake on:
//   <files>/bake_city/index.bks  the streamed city set (quest/tools/bake/bk_city.py), else
//   <files>/bake_field.bkf        the pilot's single field (one tile, always resident), else none.
struct CitySnap;
// The image buffers: true (bytes = the size of EACH of the two) while the source is ready and no buffers are set.
bool CityNeedsBuffers(size_t& bytes, std::string& log);
void CitySetBuffers(uint32_t* b0, uint32_t* b1, size_t cap_bytes);
// Before the buffers are destroyed (N5LRelease): the worker idle, the buffers and every snapshot forgotten; the next
// bake frame makes new ones.
void CityReleaseBuffers();
// Recorder thread, once per D frame with the bake on: the frame's snapshot (nullptr: none - nothing baked this frame).
// `log` gets a line when the source was opened or an image adopted.
std::shared_ptr<const CitySnap> CityFrame(const float cam[3], uint64_t frame, std::string& log);
// The status word for the bake line: none / missing / refused:<why> / loading / gen<N>:t<L0>/<L1>:l<lamps>:...
std::string BakeFieldStatus();
// ---- the live field (quest/bake/live_field.h; gta4_quest_bake bit 8 at the source's opening): the field is built by
// the game from the lamps it emits - no files. The calls above serve it too (its two image buffers, its snapshots).
// true once the process's source is the live one.
bool BakeLive();
// Recorder thread: one emitted ps6 pair with readable registers (vs = c208..c219), every frame.
void LiveNote(uint32_t frame, const float vs[12][4]);
// Recorder thread, after a frame's notes: that frame's world -> clip matrix (a mark's c8..c11) - a static lamp that
// stands well inside the view and is not emitted for a second leaves the field (the game switched it off).
void LiveView(uint32_t frame, const float mark_vp[16]);
}  // namespace quest_bake
