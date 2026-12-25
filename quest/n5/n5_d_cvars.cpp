// N5 D (S1): the D cvars, defined in their own TU of rexgpu-gta4-native
// (glue/rexglue-sdk-main/src/graphics/CMakeLists.txt) and declared in quest/n5/n5_cvars.inc. Not in
// graphics_system.cpp: a cvar defined there puts its storage into that TU's merged globals and moves the offsets of
// every later global (S0's first build: 298 functions of the N5-off path changed in offsets only, 4 in instructions).
// Same namespace as the declarations (rex::graphics::gta4_native).
//   gta4_quest_n5_d (uint, hot): the D mode while gta4_quest_n5 bit 512 (kN5D) is latched: 0 / 1 = the dry plan of
//          every frame in N5WalkEnd (n5_plan.h N5DClassify: FAR / NEAR / LEFT, the 64 KiB tile list v2 built and
//          packed, never uploaded; nothing drawn, no picture change) + the n5d-plan line; (S2) 2 = LIVE B - the plan's
//          FAR lamps drawn by one native B draw at the lamp block's head (n5_lamps_d.frag), their marks and
//          contributions skipped, NEAR and LEFT drawn by the title in place after it (GPU work: the trip; L refused);
//          >= 3 not_built. Read only while bit 512 is set (the N5-off latch reads gta4_quest_n5 alone).
//   gta4_quest_n5d_t (double, hot, 0.125): T, the NEAR rule's share of the eye (> 1: never by area).
//   gta4_quest_n5_dump (uint, hot, 0): with D, every N-th planned frame (at most one per 5 s) one "n5 lamp-dump" frame
//          line + one line per pair, spread over the next frames (n5.inc kN5DDumpLinesPerFrame); the simulator
//          quest/tools/n5/n5d_sim's input; 0 = off.
//   gta4_quest_n5d_ceiling (uint, hot, 0): D's ceiling arm while bit 512 is latched (mode 1): 1 = nearx - the frame's
//          one D chunk skips the marks and contributions of its NEAR pairs (the role skip, n5_l.inc) and draws nothing
//          in their place; the PICTURE IS WRONG (a ceiling, as NFG's lampsx); a GPU-work arm (the frame bracket, N5's
//          trip); L is refused while it is latched. (the stage C discriminator) 3 = nearc - the same chunk skips the
//          NEAR pairs' CONTRIBUTIONS only (the marks recorded; the mark cost = nearx - nearc);
//          4 = nearm - their marks only (the contributions recorded). 2 / >= 5 not_built. 0 = off (the dry plan).
//          (S2) refused with gta4_quest_n5_d 2 (one live arm at a time).
//   gta4_quest_n5d_discard (uint, hot, 1): live B's discard arm - the B module writes nothing on an empty tile, the sky
//          and a zero sum (dst bit-exact there); 0 = it adds +0 there (-0 -> +0). Read with mode 2 only.
//   gta4_quest_n5d_quads (uint, hot, 0): live B drawn as instanced TILE QUADS (our own VS / FS / pipeline on
//          nd_pipeline_layout_: only the non-empty 32 px tiles rasterised, the analytic ray) in place of the carrier's
//          full-screen primitive; 0 = the S2 draw. Read with mode 2 only, latched per frame at the walk end.
//          Its scissor is the B scissor cut to the px the carrier covers (n5_list.h N5DCarrierCoverOf); with
//          gta4_quest_n5d_discard 0 the quads add their +0 on the listed tiles only (S2 adds it over the whole B
//          scissor: -0 -> +0 there differs on a blend unit that does not keep -0 + +0 = -0) - exact vs S2 with
//          discard 1 (the default) only.
//   gta4_quest_n5d_bdiag (uint, hot, 0): live B's diagnostic arm - 1 = B drawn with its list emptied (every tile count
//          0: the constant cost of the B pass), 2 = B shaded with its output discarded (the shading cost without the
//          blend); the PICTURE IS WRONG on both (no B lamp lands): a lock A/B against live B only. 0 = off; >= 3 = off.
//          Read with mode 2 only, latched per frame at the walk end. 2 draws the bdiag 2 BUILDS (kN5LampsDDiagFsSpv /
//          kN5LampsDQDiagFsSpv; the shipped modules carry no diag test): the full-screen B module is chosen once per
//          process at its first B draw - a later change to or from 2 refuses `module` (relaunch); the quads pick their
//          build per frame.
//   gta4_quest_n5d_twin (uint, hot, 0): the twin self-check - on an O-N5-on-live-B oracle sample (control none) V also
//          draws the undamaged twin ALT0 and its dm / o0 compares exactly as on a control sample; dm must be 0 px on
//          every eye-sample (run_validate --n5d-twin; n5_ab.sh dtwin). 0 = off.
//   gta4_quest_n5d_xl (uint, hot, 0; n5res): bit 1 = live B's list may take the XL layout class (2117..2916 tiles of 32
//          px: the VR menu's eyes 1600 x 1664 and 1680 x 1744), drawn by the XL builds of the D module
//          (n5_xl_shaders_spv.h, N5DXlSpv below); 0 = today's limit of 2116 tiles (larger eyes refuse the frame:
//          tiles). Lists of <= 2116 tiles are the same bytes either way. Read with mode 2 only.
#include <cstddef>
#include <cstdint>

#include <rex/cvar.h>

#include "shaders/n5_xl_shaders_spv.h"

namespace rex::graphics::gta4_native {

REXCVAR_DEFINE_UINT32(gta4_quest_n5_d, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 D (S0 / S2): the D mode while gta4_quest_n5 bit 512 is set: 0 / 1 = the D lamp plan "
                      "(FAR / NEAR / LEFT, the 64 KiB tile list) computed every frame, nothing drawn; 2 = live B (the "
                      "FAR lamps drawn natively by one tiled draw, NEAR / LEFT by the title); >= 3 not built")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_n5d_t, 0.125, "GTA IV/Graphics/Native Renderer",
                      "N5 D: T, a bounded lamp whose footprint covers >= T of the eye (either eye) is NEAR; "
                      "> 1 = never by area")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (LAMPVOL) the night lamp levers on live B (gta4_quest_n5_d 2: FAR LAMPS ON); both 0 = today, bit for bit. A set
// debug.gta4.lampvol / debug.gta4.lampmax ("0" too) wins over the cvar (the VR menu rows write the cvars).
// K1 (lamp_vol) only while gta4_quest_dof is false (the Quest 3 port, quest/ps12/ps12_k1.h K1Allowed).
REXCVAR_DEFINE_UINT32(gta4_quest_lamp_vol, 0, "GTA IV/Graphics/Native Renderer",
                      "LAMPVOL K1: the PS12 light volume pairs (contribution PS 2673E2AF61956ECD, its output zeroed "
                      "while gta4_quest_dof is 0) are removed - mark AND contribution - by live B's role skip: 1 = the "
                      "VS2/VS5 -> VS6 pairs, 2 = every PS12 pair; 0 = drawn (today). Needs live B (FAR LAMPS)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lamp_max, 0, "GTA IV/Graphics/Native Renderer",
                      "LAMPVOL K2: at most N lamp pairs drawn by the title per frame (NEAR + LEFT cookie / other; "
                      "shadow and state pairs not counted, never cut; the camera inside a volume: never cut); the rest "
                      "(lowest screen share x brightness, 1.25 hysteresis) removed by live B's role skip. 0 = no limit")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5d_ceiling, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 D (S1): the ceiling arm while gta4_quest_n5 bit 512 is set: 1 = nearx (the NEAR "
                      "lamps' marks and contributions skipped, nothing drawn in their place: the picture is WRONG, a "
                      "ceiling measurement only); 3 = nearc (the NEAR contributions only, the marks recorded); 4 = "
                      "nearm (the NEAR marks only); 0 = off; 2 / >= 5 not built")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5d_discard, 1, "GTA IV/Graphics/Native Renderer",
                      "N5 D (S2): live B's discard arm: 1 = the B module writes nothing on an empty tile, the "
                      "sky and a zero sum; 0 = it adds +0 there")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5d_quads, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 D (S3): live B drawn as instanced tile quads (only the non-empty 32 px tiles, our "
                      "own pipeline, the analytic ray; exact vs S2 with gta4_quest_n5d_discard 1); 0 = the full-screen "
                      "carrier draw (S2)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5d_bdiag, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 D (S3): live B's diagnostic arm: 1 = B drawn with its list emptied (the constant "
                      "cost), 2 = B shaded with its output discarded (no blend); the picture is WRONG; 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5d_twin, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 D: the twin self-check on an O-N5 oracle lap (no control): V also draws "
                      "the undamaged twin ALT0 as on a control sample, so dm= must be 0 px on every eye-sample; 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5_dump, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 D (S0): every N-th D frame (at most one per 5 s) dumps its lamps as 'n5 lamp-dump' "
                      "lines (quest/tools/n5/n5d_sim); 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n5d_xl, 0, "GTA IV/Graphics/Native Renderer",
                      "n5res: bit 1 = live B (gta4_quest_n5_d 2) also at eyes of 2117..2916 tiles (1600x1664, "
                      "1680x1744) through the XL list layout and the XL module builds; 0 = the 2116-tile limit")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// c3's XL variant on O-N5 on live B (n5_list.h N5DXlHoleDamage; quest/n5/n5_cvars.inc)
REXCVAR_DEFINE_UINT32(gta4_quest_n5_neg_xl, 0, "GTA IV/Graphics/Native Renderer",
                      "N5 XL: c3's XL variant on O-N5 on live B (with gta4_quest_n5_neg 3; never in fps runs): "
                      "1 = the reached tiles >= 2116 emptied, 2 = the last column / row emptied, 3 = both; a v2 "
                      "list: no damage (VACUOUS). 0 = c3 as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// the XL builds of the D module (here, not in graphics_system.cpp: no new global in that TU): 0 = the shipped
// form's XL build, 1 = its bdiag 2 build; nullptr when the header is a placeholder or `which` is unknown
const uint32_t* N5DXlSpv(uint32_t which, size_t* bytes) {
  *bytes = 0;
  if (!::quest_nd::kN5XlShadersSpvValid) return nullptr;
  if (which == 0) {
    *bytes = sizeof(::quest_nd::kN5LampsDXlFsSpv);
    return ::quest_nd::kN5LampsDXlFsSpv;
  }
  if (which == 1) {
    *bytes = sizeof(::quest_nd::kN5LampsDXlDiagFsSpv);
    return ::quest_nd::kN5LampsDXlDiagFsSpv;
  }
  return nullptr;
}

}  // namespace rex::graphics::gta4_native
