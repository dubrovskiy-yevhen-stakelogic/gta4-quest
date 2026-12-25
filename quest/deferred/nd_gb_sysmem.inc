// ============================================================================
// GB-SYSMEM: the live cvar gta4_quest_gb_sysmem and its per-frame hand-off to the stereo layer. The
// trigger itself lives in quest/stereo/stereo_tape.cpp (namespace ndsys: WBeginRendering /
// WEndRendering / ReplayJob): the G-buffer eye scope (3 x RGBA8 + D32S8) of both eyes begins with its
// attachments in VK_IMAGE_LAYOUT_GENERAL instead of *_ATTACHMENT_OPTIMAL, the images transitioned
// OPTIMAL -> GENERAL right before the begin and back right after the end, so every later reader sees
// the layouts the renderer tracks. Only a layout changes (exact by construction; proven by the O-G
// live oracle, whose replay B is held stock by NdDrSuspendHooks -> quest_stereo::NdGbSysmemHold). Bit
// 0x10 (geom trigger): instead / as well, one no-op draw with a pass-through geometry shader right
// before the scope's end in both eyes (the bench's Direct trigger; the device needs
// gta4_quest_nd_gmem_flags 0x80 at launch). The 5 s counter line is the stereo layer's: logcat GTA4ND
// "nd-sysmem mode=... scopes_l=... per_frame_l=... held=... refused=..." (+ "geom_l=... geom_r=...
// geom_refused=..." with 0x10).
//
// Included by graphics_system.cpp inside namespace rex::graphics::gta4_native (after nd_sh_tail.inc);
// NdGbSysmemFrameStart is called once per recorded frame next to NdGmFrameStart, before the first
// scope. Off (0, the default): one relaxed store per frame, nothing else anywhere.

REXCVAR_DEFINE_UINT32(gta4_quest_gb_sysmem, 0, "GTA IV/Graphics/Native Renderer",
                      "GB-SYSMEM: the G-buffer eye scope with its "
                      "attachments in VK_IMAGE_LAYOUT_GENERAL (a sysmem / Direct trigger candidate), "
                      "bit mask: 1 RT0..2 GENERAL, 8 RT0 only (ignored with 1), 2 depth-stencil "
                      "GENERAL, 4 left eye only (same-frame A/B in one trace), 0x10 geom trigger: one "
                      "no-op draw with a pass-through geometry shader (writes nothing) at the end of "
                      "the scope, both eyes (needs gta4_quest_nd_gmem_flags 0x80 at launch for the "
                      "geometryShader feature). Exact by construction. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// GPU4 HUDSYS (quest/stereo/hud_sysmem_logic.h, stereo_tape.cpp ndsys AtBeginSmall / GeomLeft / TickSmall): the geom
// draw (the Direct trigger of the bench and of gb_sysmem 0x10) in the small colour-only eye passes that still bin -
// bit 1: one RGBA8 attachment, no depth (the HUD T6 into E; 3 bins of 1440x544, Binning ~0.1 ms per eye with the
// steady HUD, 0.7-0.9 with game text on screen); bit 2: one RGBA16F attachment, no depth (the night light pass ps16
// / ps17, 6 bins of 768x512); bit 4: left eye only (same-frame A/B in one trace). Only scopes with >= 4 draws take
// it (the 1-draw full-screen passes of the same shapes are Direct already and stay stock). Only the binning mode
// changes: the draw writes nothing (colour write mask 0, no depth / stencil, empty fragment shader, zero-area
// triangle) and the renderer's last pipeline is bound again. Needs gta4_quest_nd_gmem_flags 0x80 at launch
// (geometryShader; else every scope counts ref_dev and stays stock). Logcat GTA4ND "nd-hudsys mode=... hud_pf_l=...
// hud_pf_r=..." every 5 s while set.
REXCVAR_DEFINE_UINT32(gta4_quest_hud_sysmem, 0, "GTA IV/Graphics/Native Renderer",
                      "GPU4 HUDSYS: the geom Direct trigger in small "
                      "colour-only eye passes, bit mask: 1 one RGBA8 attachment without depth (the HUD into E), "
                      "2 one RGBA16F attachment without depth (night lights ps16 / ps17), 4 left eye only. "
                      "Scopes with >= 4 draws only. Needs gta4_quest_nd_gmem_flags 0x80 at launch. Exact by "
                      "construction (only binning vs Direct changes). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// GPU4 DSYS (quest/stereo/dsys_logic.h, stereo_tape.cpp ndsys AtBeginDsys /
// GeomLeft / TimeBegin / TickDsys): the same geom draw in the passes WITH a D32S8 depth that still bin and touch little
// of their area (trace 0424_bd: their LoadDepthStencil / LoadColor / Store / Binning are paid for the whole eye) - bit
// 1: the forward HDR passes H3 / H4 (1 x RGBA16F + depth, colour LOAD; 22 / 2 draws at night), bit 2: M1 (1 x RGBA16F +
// depth, colour CLEAR; a MEASURING arm: it writes every pixel, sysmem may cost more), bit 4:
// P11 (1 x RGBA8 + depth, ps27 / ps28), bit 8: the shared water reflection 320x180 (1 bin, Binning 1.5-1.8 ms of ~3
// per update), bit 16: left eye only. Scopes with >= 2 draws only. Needs gta4_quest_nd_gmem_flags 0x80 at launch
// (geometryShader; else every scope counts ref_dev and stays stock). Exact by construction (only binning vs Direct
// changes: the draw writes nothing, the renderer's last pipeline is bound again). A GPU time trip per lane (each pass family - M1 / fwd / P11 / water / env - counts its own executions; its first one after the flag went on
// and then every gta4_quest_dsys_trip_every-th / +1-th one gets its left taken scopes timestamped; one sample over
// _hard_ms or 3 in a row over _soft_ms on any lane, or a lane without a judged sample for quest_dsys::StallLimit
// executions, or 2 samples of a lane in a row whose scopes outran the 32-pair timestamp pool - an incomplete sum is
// never judged) turns it off until it goes 0 and back. Logcat GTA4ND "nd-dsys mode=..." every 5 s while set, the
// per-lane coverage "nd-dsys cover ..." every 30 s.
// Bit 32 M1 AUTO (quest/stereo/dsys_auto_logic.h), only with bit 2: M1's Direct trigger is chosen online per M1
// execution by an explore / exploit controller on the M1 lane's own trip samples of both modes (binning executions of
// M1 stay taken and timed, without the geom draw); A/B arm dsys 47 = 13 | 2 | 32. Without bit 2 it is ignored (logged
// once). While it is on, the trip also judges the M1 lane per mode (3 soft strikes of Direct samples or of binning
// samples trip, whatever the other mode's samples between). Logcat GTA4ND "nd-dsys auto m1 state=... pick=...
// direct_ms=... bin_ms=... scopes_d=... scopes_b=..." every 5 s.
REXCVAR_DEFINE_UINT32(gta4_quest_dsys, 0, "GTA IV/Graphics/Native Renderer",
                      "GPU4 DSYS: the geom Direct trigger in passes with "
                      "a D32S8 depth, bit mask: 1 forward HDR H3 / H4 (RGBA16F, colour LOAD), 2 M1 (RGBA16F, colour "
                      "CLEAR; measuring arm), 4 P11 (RGBA8), 8 the shared reflection (RGBA16F <= 512x512), 16 left "
                      "eye only, 32 M1 AUTO (with 2 only: M1's Direct vs binning chosen online per frame from the trip's "
                      "timed M1 samples of both modes). Scopes with >= 2 draws. Needs "
                      "gta4_quest_nd_gmem_flags 0x80 at launch. Exact by construction (only binning vs Direct "
                      "changes). Per-frame GPU time trip. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_dsys_trip_soft_ms, 12, "GTA IV/Graphics/Native Renderer",
                      "GPU4 DSYS trip: one lane's left taken scopes' GPU ms on its sampled execution; 3 samples of "
                      "a lane in a row above it turn gta4_quest_dsys off until it goes 0 and back (4..200)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_dsys_trip_hard_ms, 40, "GTA IV/Graphics/Native Renderer",
                      "GPU4 DSYS trip: one lane sample above it turns gta4_quest_dsys off (8..500)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_dsys_trip_every, 8, "GTA IV/Graphics/Native Renderer",
                      "GPU4 DSYS trip: each lane's first execution after the flag went on and then every N-th / "
                      "N+1-th one is timestamped (1..64; each stamp drains the GPU a little, a sparse sample keeps "
                      "the A/B fair)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// RecordNativeFrame, before the first scope of the recorded frame.
inline void NdGbSysmemFrameStart() {
#if REX_PLATFORM_ANDROID
  quest_stereo::NdSetGbSysmem(REXCVAR_GET(gta4_quest_gb_sysmem));
  quest_stereo::NdSetHudSysmem(REXCVAR_GET(gta4_quest_hud_sysmem));  // GPU4 HUDSYS
  quest_stereo::NdSetDsys(REXCVAR_GET(gta4_quest_dsys), REXCVAR_GET(gta4_quest_dsys_trip_soft_ms),  // GPU4 DSYS
                          REXCVAR_GET(gta4_quest_dsys_trip_hard_ms), REXCVAR_GET(gta4_quest_dsys_trip_every));
#endif
}
