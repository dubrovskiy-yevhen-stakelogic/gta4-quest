// STEP 0 SPLIT CENSUS (gta4_quest_occ_split, default 0; DIAGNOSTIC only, the picture never changes): the per-draw
// record the renderer attaches to a census draw (quest/occ/occ_truth_logic.h Draw::sp). Std only. Kept apart from
// occ_split_logic.h so the header can carry the record without the split's logic.
#pragma once

#include <cstdint>

namespace quest_occ {

// SplitInfo::word bits. The geometric hook (quest/occ/occ_split_rec.inc OccSplitDraw, RecordIndexedPrimitive after
// BindCommonDrawState) sets kSpNoted and either an unknown reason or the per-eye verdicts.
enum : uint32_t {
  kSpNoted = 1u << 0,       // the geometric hook ran for this draw
  kSpUnkShift = 1,          // bits 1..4: unknown reason (kUnk*), 0 = known
  kSpUnkMask = 0xFu << 1,
  kSpFcL = 1u << 5,         // eye L: every corner outside one frustum plane (x, y, w < 0; z only without clamp)
  kSpFcR = 1u << 6,
  kSpWinL = 1u << 7,        // eye L: out by a frustum plane or a pixel edge of scissor x window (includes kSpFcL)
  kSpWinR = 1u << 8,
  kSpTopL = 1u << 9,        // eye L: out by the window's top edge alone (window top below the scissor top)
  kSpTopR = 1u << 10,
  kSpNearL = 1u << 11,      // eye L: a corner at w <= kWMin: no rect / depth (rect = the eye's rect, zn = nearest)
  kSpNearR = 1u << 12,
  kSpClamp = 1u << 13,      // depth clamp: z planes and the depth classes are not evaluated
  kSpTri = 1u << 14,        // the per-triangle subset ran on this draw (gta4_quest_occ_split bit 4)
  kSpGeL = 1u << 15,        // ... and no triangle can draw a sample in eye L (nd_tri_cull.h, every triangle culled)
  kSpGeR = 1u << 16,
  kSpWinOnL = 1u << 17,     // the eye's window was active for this draw
  kSpWinOnR = 1u << 18,
};
// Unknown reasons (SplitInfo::word bits 1..4).
enum : uint32_t {
  kUnkNone = 0,
  kUnkRun = 1,      // an instanced / merged draw (A-full run): one query for several title draws
  kUnkNote = 2,     // no geometric note for this Vulkan draw (not an indexed RecordIndexedPrimitive draw, a second
                    // Vulkan draw of the same mark, or a stale mark)
  kUnkB1 = 3,       // NdCensusBounds 1: skinned (BLENDWEIGHT / BLENDINDICES)
  kUnkB2 = 4,       // 2: position not FLOAT3 / FLOAT4
  kUnkB3 = 5,       // 3: no declaration / position / stream / buffer
  kUnkB4 = 6,       // 4: DrawPrimitiveUp
  kUnkB5 = 7,       // 5: partial scan
  kUnkB6 = 8,       // 6: the VS reads VertexIndex / InstanceIndex
  kUnkSlice = 9,    // no kept SPIR-V, no affine gl_Position slice, bank or evaluation refused
  kUnkView = 10,    // scope not taped (multiview / shared / dead), no viewport / scissor
  kUnkPos = 11,     // the slice's position attribute is not the bounds' FLOAT3 element
  kUnkCorner = 12,  // a non-finite clip corner
  kUnkPrim = 13,    // not a triangle list / strip / fan / quad list (points / lines have width, a rectangle list's
                    // implied 4th vertex lies outside the indexed vertices' hull)
  kUnkTemp = 14,    // E8's temporal / trace / conflict gates (temporal scene / instance / shader, fire / bulb / phone /
                    // tv trace, the R7 / E9 draw)
  kUnkNan = 15,     // a non-finite indexed POSITION (NdCensusBounds skips it; E8 keeps it unknown)
  kUnkCount = 16    // (SplitInfo::word holds 4 bits: 15 is the last reason)
};
inline constexpr const char* kUnkName[kUnkCount] = {"-",  "run",   "note", "b1",  "b2",     "b3",   "b4",   "b5",
                                                    "b6", "slice", "view", "pos", "corner", "prim", "temp", "nan"};
// SplitInfo::st: the draw's fixed-function state as rule T's eligibility needs it (OccMarkDraw, every G draw).
enum : uint16_t {
  kStClamp = 1,      // depth clamp
  kStClipPl = 2,     // user clip planes
  kStBias = 4,       // depth bias
  kStPoly = 8,       // polygon mode not fill
  kStSmask = 16,     // sample mask not all ones
  kStDfunc = 32,     // depth test off, or its function not GREATER / GEQUAL (reversed-Z)
  kStNoWrite = 64,   // depth write off
  kStSside = 128,    // a stencil fail / depth-fail op not KEEP
  kStStest = 256,    // stencil test on with a function not ALWAYS (either face)
  kStAlpha = 512,    // alpha test or alpha-to-mask
  kStNe = 1024,      // no effect by state: colour write mask 0, no depth write, every stencil op KEEP
  kStValid = 0x8000  // the state bits were written (OccMarkDraw of a split frame)
};

struct SplitInfo {
  uint32_t word = 0;
  uint16_t st = 0;
  uint16_t scope = 0;           // the census frame's scope ordinal (vkCmdEndRendering count, occ_stereo.inc)
  int16_t rect[2][4] = {};      // per eye: x0, y0, x1, y1 (half-open target pixels; empty when x1 <= x0)
  float zn[2] = {0.f, 0.f};     // per eye: the box's nearest raw depth (reversed-Z: the LARGEST value)
  float zf[2] = {0.f, 0.f};     // per eye: the box's farthest raw depth (the smallest value)
  float zp[2] = {0.f, 0.f};     // per eye: the clipping pad already in zn / zf (the near-miss counter obm reads the
                                // unpadded nearest depth zn - zp)
  uint16_t tw = 0, th = 0;      // the target's size (the depth grid must be the same size)
  uint32_t cap = 0;             // violation capture (occ_split_cap.h): the draw's SplitCap index + 1 in its frame
                                // slot's pool, 0 = none (gta4_quest_occ_split_vio_log / _unk_top 0: always 0)
  uint32_t Unk() const { return (word & kSpUnkMask) >> kSpUnkShift; }
  void SetUnk(uint32_t why) { word = (word & ~kSpUnkMask) | kSpNoted | ((why & 0xFu) << kSpUnkShift); }
};

}  // namespace quest_occ
