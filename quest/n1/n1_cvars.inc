// N1 "the tail": cvars, the latch, the state, S0's producer side (the eye companion E, the present plan, the RGBA8
// present pipelines, E's release barrier), the census dry run of TAIL / F2, the GPU trip (N0's frame bracket and
// NfgTrip) and the GTA4NFG n1 line. Included by
// graphics_system.cpp inside rex::graphics::gta4_native after quest/nfg/n3_sh.inc. The pure part:
// quest/n1/n1_logic.h (host test quest/n1/tests/n1_tests.cpp). The consumer (the XR-1 copy E -> ring as
// vkCmdCopyImage, the O-S0 compare) is in vulkan_presenter.cpp QuestGuestCopy and quest/xr/quest_xr.cpp.
//
// TAIL / F2 / E16 stay off (2 / 4 / 64 are look items).
//   gta4_quest_n1 (uint, hot reload, default 1 = S0; latched once per present)
//     1   S0: T7 writes E (RGBA8 companion of the mailbox image, quest/n1 + presenter.h EyeCompanionOwner) with an
//         RGBA8 pipeline of the same present module; the XR-1 copy of that publication is vkCmdCopyImage E -> ring
//         (both eyes, the XRW rect kept; 885 stays the pose / AppSW / XRW key). Whole-eye frames (and O-S0 sample
//         frames) write 885 too (the dual write: 885's periphery stays current for a legacy fallback). Refusals:
//         n1_logic.h NdN1Reason (xr_inactive, ceiling, trip, hdr_output, output_mode, temporal, uses_presenter, diag,
//         extent, g3, no_eye, periphery_init, refused). Exactness: <= 1 code at ring codes (the store / dither model).
//     2   TAIL (needs 1; NOT EXACT - a look-class item, default off):
//         T4 (the final composite), TAA LITE and the HUD draw into E instead of 813 and T7 is not recorded. The
//         redirect is at the attachment level (N1TailRedirect: a target whose colour 0 is 813 gets E's view and RGBA8
//         format; the surface stays 813 for placement / claims /
//         materialization / layouts), E's layout is tracked by a shell surface (TAA LITE's target, the frontbuffer
//         resolve's source). A11 shows the shell and records the debt (the next frame pays the deferred frontbuffer
//         resolve from that frame's E, sampled in SHADER_READ_ONLY, never transitioned; lost when an E was destroyed
//         since: debt_lost=); A11 refusing the final resolve = the late path (RecordResolve from the shell, never a
//         swap; late=). Plan refusals (NdN1Reason, trefuse[..]): every S0 reason, no_composite, whole_eye (whole-eye
//         frames run the legacy tail with S0's dual write), window_changed, a11_predict, flash_guard (flash guard 2 /
//         stale guard on), extra_813 (a resolve of 813 / 813 at MRT 1..3 or depth after T4), t4_shared_scope (T4
//         blends or masks a channel: it would read E's old picture), t4_coverage (T4's viewport /
//         scissor short of 813, or a depth / stencil / alpha test / alpha-to-mask: an unwritten pixel would show E's
//         old picture), uses_presenter (a presenter draw in (T4, last)), two_queue, oracle_frame (bit 16: every n-th
//         TAIL plan runs the legacy tail and its S0 present is the O-S0 sample). Record-time refusals at T4's loop top
//         (arm[..], late_refuse=): merged, src, extent, no_view, pending_clear (an open deferred clear scope clears
//         813) - before anything is drawn into E (free and exact); arm[t4_skipped] is a defect (T4's draw not
//         recorded after the redirect: the publication is refused, E damaged). RGBA8 pipeline variants of T4 / HUD
//         build on first use (warm_built= frames with a synchronous build of a pipeline drawing into E; no async warm).
//     4   F2 (needs 2; built; quest/n1/n1_f2.inc): T4 samples HDR 813 through HdrTap (T1's x2
//         and fp16 sanitize after the filter, the tap clamped to the eye window - a SPIR-V rewrite of T4's module) and
//         T1 (813 -> 823) is lazy: deferred at its command, dropped at T4's arm when TAIL armed (t1_elided=), recorded
//         there otherwise (t1_late=; exact). Refusals: TAIL's, then t1_exp / t1_shape / f2_lazy / f2_module (the walk
//         plan). O-F2 with bit 16 (n1-of2 lines; controls c1 exponent 0 / c2 shift with bit 32).
//     64  E16: NOT BUILT (needs K2): refused "not_built".
//     8   census: the TAIL / F2 dry run per frame (NdN1Decide with the facts this build sources; also
//         extra_813 / t4_shared_scope from the frame plan and, with gta4_quest_nfg_census on, F2's t1_exp / t1_shape
//         and the order-aware lazy-823 readers; warm / xrw stay unsourced), the debts paid (NfgNoteDebtPaid), the S0
//         output-mode mix (dither off counted apart).
//     16  O-S0 oracle: every gta4_quest_n1_n-th S0 present writes 885 and E; XR shows E, the check blits 885 next to it
//         and the presenter's XR code compares them on the CPU (NdN1DiffStats: max |d| <= 1, the |d| = 1 share per
//         band <= the model + 2 points, the model weighted by the sample's reference histogram; debug.gta4.n1_rules
//         picks the store-rounding model, default 1 = T7's fp16 store truncates (consistent with O-S0).
//         Under rules 1 / 7 every diff must go up (E = 885 + 1; > 1 % down FAILs), and an exact-class variant (S0t
//         under rules 1 / 7) FAILs on any diff.
//     32  negative controls on the sample frames instead of the oracle (never in fps runs): c1 a 1 px copy shift, c2
//         the dither x4 module (dithered in every accepted output mode, also the dither-off 0x44 / 0x04), c3 a stale E
//         (T7 -> E skipped), c4 the half-code bias module (one code up on ~half the colour channels: seen only by the
//         share check); XR shows 885 on those frames. Each must be seen. (a sample frame's
//         XR-1 copy is whole under XRW, the compare runs in ~4 MB chunks over the next presenter calls and leaves c1's
//         unwritten column out; validator rules for c3 / NEG engagement in run_validate.py.)
//   E is released by the refresher once bit 1 has been clear for 8 latched frames (N1WantRelease; e_released= / the
//   presenter's live e_bytes= on the line); the RGBA8 pipelines are built at the latch, not mid-lap.
//   gta4_quest_n1_n       (uint, default 64): the O-S0 sample period in S0 presents.
//   gta4_quest_n1_whole (uint, hot reload, default 0; latched with gta4_quest_n1, needs bit 1): bit 1 WX0 - on a whole-
//         eye frame S0 skips T7 -> 885 (the dual write's half the screen never shows: it shows E) once this mailbox
//         image's 885 had one whole write in a published refresh (P885, quest_n1::N1OutState; until then today's dual
//         write runs and sets it). Bit-exact on screen.
//         Bits 2 / 4 (WX1) are not built: dropped. O-S0 sample frames keep the dual write. Line block wx0[...].
//         A windowed frame's dual write covers only the eye windows (the stereo tape's clamp), so with WX0 an O-S0
//         sample on an image whose 885 periphery is stale would compare 885's old periphery with
//         E's: due samples wait for a comparable frame (quest_n1::N1SampleTake, os0_held= / os0_merged=).
//   gta4_quest_n1_whole_885_every (uint, hot reload, default 0): with WX0, every N-th whole-eye frame OF EACH MAILBOX
//         IMAGE keeps the dual write anyway (N1OutState::wholes; a global counter with N a multiple of the
//         3 images always hit the same image); 0 = never by this rule.
//   gta4_quest_n1_whole_age_max (uint, hot reload, default 4): with WX0, a whole-eye frame keeps the dual write once
//         this image skipped 885 that many times since its last whole write (N1OutState::age):
//         885's periphery is at most age_max + 1 of the image's whole-eye frames old (~3 x 32 frames each at refresh
//         32), so an S0-refused frame shown through a layer rect that grew in flight (theater flip, margin / prop
//         change) never shows a periphery minutes old. 0 = no bound (research only). Whole-eye frames whose eye
//         windows changed / that follow a whole frame (the theater: quest_n1::kN1WxWindowForce) always keep it.
//   gta4_quest_n1_variant (uint, default 0): 0 = E's pipeline runs today's present module (hdr_present_ps); 1 = the S0x
//         module (the SDR output rounded through fp16 before the UNORM8 store: quest/n1/shaders/n1_present_spv.h);
//         2 = S0t (the SDR output truncated to fp16 - T7's RTZ fp16 store - before the UNORM8 store: exact against
//         the legacy path when the blit and the UNORM8 store share a rule).
// Refusals (whole bits, "n1 refused" on a change): unknown bits, a missing dependency (2 / 64 need 1, 4 needs 2, 16 needs
// an item, 32 needs 16), not built, debug.gta4.nfg_ceiling != 0, no frame timestamps, the trip.
// GPU SAFETY: while a GPU bit is latched, N0's frame bracket (NfgFrameStart / NfgFrameEnd) feeds NfgTrip (60 ms floor,
// 2x median for 3 frames, 200 ms absolute): a trip drops every n1 bit until the cvar changes ("n1 trip"). S0 replaces
// T7's target (one more draw only on whole-eye / sample frames: the dual write); the XR-1 copy runs in the presenter's
// submit, outside the bracket (xr_ts times it). The trip catches slow frames, not a fence that never signals.
// LINE (logcat GTA4NFG, every ~5 s while a bit is set, once more after it goes to 0):
//   n1 bits=<latched> (names) cvar= f= refused[...] take[s0,tail,f2]=a,b,0 presents= refuse[<reason>:n,..] whole= dual=
//   dither_off= e_written= e_created= e_released= e_bytes= debt= late= late_refuse= debt_lost= flash_refused=
//   t1_elided=0 warm_queued=0 tail[frames= trefuse[<reason>:n,..] arm[<kind>:n,..] late_failed= missing= a11_other=
//   debt_e= warm_built= presenter= a11= debt_failed= debt_again= flash_late= x813=] copies= busy= census[frames=,tail[<reason>:n,..],f2[..],unsourced=warm|xrw,f2_t1=<frames>,
//   lazy823=<frames>/<sum>] oracle[os0:<PASS|FAIL|VACUOUS|INVALID> n= pass= fail= vacuous= invalid= max= d1share=
//   up=<share|-> rules=<n|-> fail[max,exact,down,share]=a,b,c,d] controls[c1:ok/blind/vacuous,c2:..,c3:..,c4:..]
//   samples[oracle,c1,c2,c3,c4]= variant= trip= gpu_ms=avg/max n=
//   (up=-: no one-code diff in the window; rules = the model the XR gate used for the last oracle sample)
//   (TAIL: take[..tail] = frames that showed E and were published; tail frames = TAIL plans; late = A11 refused the
//   final resolve, recorded from E; late_refuse = arm refusals; debt_lost = A11 debts that could not be paid from E;
//   flash_refused = A11 / armed TAIL frames whose publication a present judge refused (flash_late = the same on late-
//   path frames, judged with late=); missing = armed frames that reached the present without a final resolve;
//   presenter = TAIL frames with a legacy uses_presenter draw (885 written, not in E); debt_e = debts paid from E
//   (recorded), debt_failed = refused by RecordResolve, debt_again = dropped (the next frame resolved the generation
//   again), a11 = debts recorded: a11 = debt_e + debt_failed + debt_lost + debt_again up to the window edges; x813 =
//   813 read / materialized after T4's draw (a placement alias the plan cannot see); t1_elided / warm_queued: F2 / an
//   async warm, not built: 0. presents= / e_written= / dual= / whole= are S0's present-site counters: they exclude
//   TAIL frames (N1PlanPresent / N1AfterPresent do not run there); S0's gates in run_validate are judged on S0-only
//   lines.)

#include "n1/n1_logic.h"
// (quest/n1/shaders/n1_present_spv.h is included at graphics_system.cpp's top: global ::quest_nd)

REXCVAR_DEFINE_UINT32(gta4_quest_n1, 3, "GTA IV/Graphics/Native Renderer",
                      "N1 tail bits: 1 S0 (T7 into an RGBA8 eye companion, "
                      "XR-1 a vkCmdCopyImage), 2 TAIL (needs 1: T4 / TAA / HUD into E, T7 not recorded; look class, "
                      "not exact), 4 F2 (needs 2: T4 reads HDR 813 through HdrTap, T1 lazy), 8 census (TAIL / F2 dry "
                      "run), 16 O-S0 / O-F2 oracle, 32 negative controls; 64 E16 not built. 0 = off (the legacy tail); "
                      "default 3 (S0 | TAIL)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n1_n, 64, "GTA IV/Graphics/Native Renderer",
                      "N1 O-S0 sample period (every N-th S0 present runs the oracle / a control)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n1_whole, 0, "GTA IV/Graphics/Native Renderer",
                      "WX0: bit 1 = on whole-eye frames S0 skips T7 -> 885 (the screen "
                      "shows E) once the mailbox image's 885 had one whole write (P885); exact on screen. Needs "
                      "gta4_quest_n1 bit 1. Bits 2 / 4 (WX1) not built. 0 = today's dual write (default)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n1_whole_885_every, 0, "GTA IV/Graphics/Native Renderer",
                      "WX0: every N-th whole-eye frame of each mailbox image keeps the 885 dual write (0 = never by "
                      "this rule, default)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n1_whole_age_max, 4, "GTA IV/Graphics/Native Renderer",
                      "WX0: a whole-eye frame keeps the 885 dual write once this mailbox image skipped 885 this many "
                      "times since its last whole write (default 4; 0 = no age bound, research only)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n1_variant, 0, "GTA IV/Graphics/Native Renderer",
                      "N1 S0 present module: 0 today's hdr_present_ps, 1 S0x (fp16 round trip before the UNORM8 "
                      "store), 2 S0t (fp16 truncation before the UNORM8 store: T7's RTZ fp16 store reproduced)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// With gta4_quest_n1 bit 4, a draw / clearing resolve in (T1, T4) that matches 813 by EDRAM address only no longer
// refuses the lazy T1 when both guest placement keys decode and differ (quest_n1::N1F2Write813Kind, counted w813k); an
// equal key at another address is refused instead. Every F2 frame then checks 813's writer serial / image / view
// between the deferral and T4's arm (quest_n1::N1F2KeyGuard): a change sends the frame late
// (f2k[serial,image,view,walkview] > 0 = a defect of the walk's proof). 0 = today's rule.
REXCVAR_DEFINE_UINT32(gta4_quest_n1_f2_key, 0, "GTA IV/Graphics/Native Renderer",
                      "F2-K: 1 = the lazy-T1 rule of F2 (gta4_quest_n1 bit 4) compares guest placement keys for "
                      "writes matching 813 by EDRAM address only (foreign key = not a write of 813) and guards 813's "
                      "serial / image / view up to T4's arm. 0 = today's address rule (default)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// F2-E (quest/n1/n1_f2.inc N1F2EdgeV): with gta4_quest_n1 bit 4, the inner eye-window band of T4 (kN1F2EdgeBand texels
// at each clamped side) drawn the legacy way over HdrTap's picture: T1 written only in strips around the band (the
// band T1) at the first command after T4, then T4's own module on 823 into E per band rect. Refused at the arm (T1
// there, T4 legacy: exact) when T4 blends colour 0; any other doubt falls back at V to the full T1 + T4 legacy over
// the whole eye (exact, counted f2e[fb...]). O-F2 judges strictly (band max
// 0) with bit 1 or 2. 0 = today (default).
// (F2-E under T4 foveation) with gta4_quest_vrs_post's T4 bit the band passes and O-F2's replays begin with T4's post
// hint and must take the rate map T4's scope took (checked per scope), the legacy rects snapped outward to whole rate
// texels; doubts fall back at V (f2efov[...]).
REXCVAR_DEFINE_UINT32(gta4_quest_n1_f2_edge, 0, "GTA IV/Graphics/Native Renderer",
                      "F2-E: 1 = F2's inner eye-window band drawn the legacy way (band T1 + T4's own module per "
                      "band rect, exact by construction; per-window f2e[...] counters) and O-F2 judged strictly; 2 = "
                      "the strict O-F2 judge alone (today's F2). 0 = today (default)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// F2-E form A (quest_n1::N1F2BandMergeOf): only inside F2-E (gta4_quest_n1_f2_edge bit 1), latched per frame with it
// (N1Frame::f2_band). Bit 1: the band T1 as one scope (RecordResolveConversion), bit 2: the band T4 as one scope
// (N1F2EdgeBandMerged) - the same draws, scissors and order as today's scope per rect. 3 = form A. 0 = today's command
// stream exactly (default; no f2eband[...] block).
REXCVAR_DEFINE_UINT32(gta4_quest_n1_f2_band, 0, "GTA IV/Graphics/Native Renderer",
                      "F2-E form A: 1 = the band T1 as one dynamic-rendering scope, 2 = the band T4 as one scope, 3 = "
                      "both (form A; f2eband[...] counters). Only with gta4_quest_n1_f2_edge 1. 0 = today's scope per "
                      "band rect (default)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// GPU4 F2 (quest/n1/n1_f2_walk_lite.h): the recorder's cost of F2's walk plan (N1F2WalkPlan). With gta4_quest_n1 bit 4,
// its three command scans (T1's search, the previous frame's 823 readers before T1, the 823 readers / writers after T4)
// read the worker's NdCmdLite records (64 B, the generations contiguous) of a frame the plans accepted instead of the
// ~3 KB commands - the same answers (host test n1_f2_lite_tests.cpp); 2 = both, the decision from today's loops, the
// two compared and timed (f2lite[...]). 0 = today's loops (default).
REXCVAR_DEFINE_UINT32(gta4_quest_n1_f2_lite, 0, "GTA IV/Graphics/Native Renderer",
                      "GPU4 F2: 1 = F2's walk plan scans the NdCmdLite records instead of the commands (same "
                      "decisions; f2lite[...] block: walk time), 2 = both, decided by today's loops, compared and "
                      "timed (oracle). Only with gta4_quest_n1 bit 4. 0 = today's loops (default)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// GPU7 F2N FAIL record (quest_n1::N1F2LocateInterior / N1F2Census813): on every O-F2 sample both eyes' 813 are copied
// raw with the replays (oracle samples only: gta4_quest_n1 bit 16).
// Bit 0: an interior difference (A vs B, or the live E vs B) logs `n1-of2rec` lines - eye, frame, kind, the first
// differing channels (x, y, ch, A / B / E codes), the 4 x 4 raw 813 texels around the first, the sample's rate identity
// (at most quest_n1::kN1F2RecMax per session). Bit 1: one `n1-of2tex` line per sample and eye - 813's texels in the
// window by fp16 class (zero / sub / dark < 2^-11 / big >= 32752 / non-finite). Bit 2: control samples get records
// too (a neg lap proves the record path). 0 = off (default; nothing copied).
REXCVAR_DEFINE_UINT32(gta4_quest_n1_f2_rec, 0, "GTA IV/Graphics/Native Renderer",
                      "GPU7 F2N: O-F2 FAIL record. Bit 0 = log the differing channels + the raw 813 texels around "
                      "them (n1-of2rec), bit 1 = 813 texel class census per sample (n1-of2tex), bit 2 = controls too. "
                      "Oracle samples only. 0 = off (default)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// F2C (quest_n1::N1TaaDirectBits / N1F2BandTargetOf): F2 together with TAA DIRECT. 1 (default) = TAA DIRECT's gate
// accepts gta4_quest_n1 with F2 (7, and the O-F2 laps' 23 / 55 / 15); on a frame whose T4 it staged into its private P,
// V's F2-E band passes draw into P and O-F2's live image is P; a state mismatch at V recovers P -> E (stock TAA) and
// draws the band into E (f2c[fb]). 0 = the kill switch: F2 refuses TAA DIRECT (gpu7-f2n's rule: F2 + the stock FULL 35,
// exact - the device oracle's comparison arm). Latched with gta4_quest_n1 every frame.
REXCVAR_DEFINE_UINT32(gta4_quest_n1_f2_taa, 1, "GTA IV/Graphics/Native Renderer",
                      "F2C: 1 = TAA DIRECT (taafuse) may take T4 on F2 frames (gta4_quest_n1 bit 4), F2-E's band then "
                      "drawn into TAA DIRECT's image P (f2c[...] block); 0 = F2 refuses TAA DIRECT (stock FULL). "
                      "Default 1")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(quest_n1::kRsCount <= 64, "n1 reasons fit the line");
// The RGBA8 present modules: kN1VarCount variants (plain / S0x / S0t), then the c2 (NEG) module of each, then the c4
// (BIAS) module of each.
inline constexpr uint32_t kN1NegModule = quest_n1::kN1VarCount;
inline constexpr uint32_t kN1BiasModule = 2u * quest_n1::kN1VarCount;
inline constexpr uint32_t kN1Modules = 3u * quest_n1::kN1VarCount;

// The present's S0 target (RecordPresent's n1 argument; N1PlanPresent fills the inputs, RecordPresent the outputs).
struct Gta4NativeGraphicsSystem::N1PresentTarget {
  VkImage eye = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;  // the RGBA8 present pipeline (module per variant / control)
  bool layout_valid = false;             // E rests in SHADER_READ_ONLY (else its acquire discards from UNDEFINED)
  bool dual = false;                     // also draw T7 into 885 (whole-eye / sample frames)
  bool skip_e = false;                   // c3: E keeps its previous contents (no acquire, no draw)
  // out
  bool taken = false;                    // S0 ran (E or, with skip_e, the sample's 885)
  bool e_written = false, out_written = false;
  uint32_t output_mode = 0;
  quest_n1::NdN1Reason reason = quest_n1::kRsOff;
};

struct Gta4NativeGraphicsSystem::N1State {
  // experiment. State belongs to the graphics recorder, never to a guest resource.
  uint32_t cxMode=0;  // 1 price / 2 P vs B / 3 scratch-only exposure control / 4 drain
  bool cxTaped=false, cxNoWin=false, cxExact=false;
  VkCommandBuffer cxCb=VK_NULL_HANDLE;
  VkImage cxScene=VK_NULL_HANDLE;
  VkImageView cxView=VK_NULL_HANDLE;

  // ---- latch ----
  uint32_t latched_frame = UINT32_MAX;
  uint32_t cvar = 0, n = 64, variant = 0, bits = 0, tripped = 0;
  // (WX0) gta4_quest_n1_whole as read / latched (quest_n1::N1WholeLatch), gta4_quest_n1_whole_885_every,
  // gta4_quest_n1_whole_age_max (the every-N and age rules count per mailbox image: quest_n1::N1OutState)
  uint32_t whole_cvar = 0, whole = 0, whole_every = 0, whole_age_max = 4;
  // gta4_quest_n1_f2_edge / gta4_quest_n1_f2_band latched in N1Latch right after gta4_quest_n1: the frame's F2-E
  // decision (N1F2DeferT1 at T1, O-F2's strict judge) uses these, never a mid-frame cvar read
  uint32_t f2_edge_cvar = 0, f2_band_cvar = 0;
  std::array<uint32_t, quest_n1::kLrCount> refused{};
  uint32_t last_logged = 0;
  // ---- counters (cumulative; the 5 s line prints window deltas) ----
  struct Counters {
    uint64_t frames = 0, presents = 0, take_s0 = 0, whole = 0, dual = 0, dither_off = 0, e_written = 0;
    uint64_t e_created = 0, debt = 0;
    std::array<uint64_t, quest_n1::kRsCount> refuse{};
    std::array<uint64_t, 8> samples{};  // by kind (0 unused, 1 oracle, 2 c1, 3 c2, 4 c3, 5 c4; 6-7 unused)
    uint64_t dry_frames = 0;
    std::array<uint64_t, quest_n1::kRsCount> dry_tail{}, dry_f2{};
    uint64_t gpu_n = 0, trips = 0;
    double gpu_sum = 0.0;
    // TAIL (bit 2): frames planned / shown with E, the plan's refusals, the arm's record-time refusals, the late
    // path (A11 refused the final resolve: recorded from E) and its failures, armed frames that never reached the
    // final resolve, the A11 debt paid from a past frame's E / lost, publications refused by a present judge,
    // frames whose tail built a pipeline synchronously (the RGBA8 variants' first use: warm_built)
    uint64_t tail_frames = 0, take_tail = 0, late = 0, late_failed = 0, tail_missing = 0, a11_other = 0;
    uint64_t tail_presenter = 0;  // armed frames with a legacy uses_presenter draw (885 written: lost under TAIL)
    uint64_t debt_e = 0, debt_lost = 0, flash_refused = 0, warm_built = 0;
    // A11 debts recorded from E (a11), debts whose RecordResolve from E failed (debt_failed), debts dropped because
    // the next frame resolved the generation again (debt_again): a11 = debt_e + debt_failed + debt_lost + debt_again
    // up to the window edges; judge refusals on late-path frames (flash_late: the texture path after an A11
    // publication, structurally suspect to the flash judge - judged with late=, not with flash_refused=, which now
    // counts the A11 / armed frames only); record-time reads / writes of 813 the plan cannot see (x813: a resolve
    // whose placement owner is 813, a placement materialization into / out of 813 after T4's draw)
    uint64_t a11 = 0, debt_failed = 0, debt_again = 0, flash_late = 0, x813 = 0;
    std::array<uint64_t, quest_n1::kRsCount> tail_refuse{};
    std::array<uint64_t, quest_n1::kArCount> late_refuse{};
    // F2's census sources (NfgPlanFrame with gta4_quest_nfg_census): frames with T1's shape sourced, frames with an
    // 823 reader after T1 other than T4 and their sum (the order-aware lazy-823 counter)
    uint64_t f2_src = 0, lazy823_frames = 0, lazy823 = 0;
    // F2 (bit 4; quest/n1/n1_f2.inc): TAIL plans with bit 4 (frames) and F2's refusals there, the walk plan's
    // verdicts, the frames that showed E with T4 on HdrTap (take_f2), T1 deferred / dropped (t1_elided) / recorded
    // late at the arm (t1_late: TAIL refused) / failed, defects (lost: TAIL disarmed at T4's own target after F2 went
    // live; unreached: T1 deferred but T4's arm never reached; pipe_failed), the edge push (untaped / open), O-F2
    // (samples by kind, verdicts, controls, skips, the band's one-code channels)
    uint64_t cxModes[5]={}, cxDenied=0, cxStage=0, cxFull=0, cxNoWin=0, cxFb=0, cxPo=0, cxDirect=0;
    uint64_t f2_frames = 0, take_f2 = 0, t1_deferred = 0, t1_elided = 0, t1_late = 0, t1_failed = 0;
    uint64_t f2_lost = 0, f2_unreached = 0, f2_pipe_failed = 0, f2_edge_untaped = 0, f2_edge_open = 0;
    uint64_t f2_skips = 0, f2_band_d1 = 0;
    // F2 frames TAIL did not show (S0's) and those of them that missed N1AfterPresent (a defect); arm refusals for
    // T1's content source (placement owner / content / an open R3 debt: late); walk facts: previous-frame 823 readers
    // before S2, a CPU readback of 823, T4's HDR sampler unfit for the clamp (min != mag / aniso / border)
    uint64_t f2_s0 = 0, f2_no_after = 0, f2_src_late = 0, f2_prev823 = 0, f2_cpu823 = 0, f2_filter = 0;
    std::array<uint64_t, quest_n1::kRsCount> f2_refuse{}, f2_walk{};
    // (f2fix) live F2 frames by the family HdrTap patched (0 stock, 1 override); walk refusals of T4's module by
    // family; arm refusals because gta4_quest_composite_filter moved since the plan; warm frames and their failures;
    // the lazy rule's parts by frame (N1State::kF2LazyPartNames) and the first offenders logged
    std::array<uint64_t, 2> f2_fam{}, f2_fam_refused{};
    uint64_t f2_fam_late = 0, f2_warm = 0, f2_warm_failed = 0, f2_lazy_logged = 0;
    std::array<uint64_t, 5> f2_lazy_part{};
    // (F2-K) walk plans with the key rule, frames with a foreign-key write forgiven (w813k), the arm guard's
    // mismatches by kind (serial, image, view, the walk's view: frames sent late; expected 0)
    uint64_t f2k_frames = 0, f2k_w813k = 0, f2k_late = 0;
    std::array<uint64_t, 4> f2k_guard{};
    // key frames with T1 at its own place for O-F2 (quest_n1::N1F2KeyInPlace), those with a forgiven write (the samples
    // that test F2-K itself)
    uint64_t f2k_inplace = 0, f2k_inplace_foreign = 0, f2k_neg813 = 0;  // (+ c3 clears recorded: N1F2Neg813)
    // by kind (1 oracle, 2 c1, 3 c2, 4 c3, 5 c4, 6 c5: c3 / c4 / c5 not printed here, see f2ctl / f2e / f2efov)
    std::array<uint64_t, 8> f2_samples{};
    // (F2-E) frames live with the edge bit at the arm, of them: exact (the band work ran at V), in place (T1 at its own
    // place), band-checked O-F2 samples; fallbacks / arm refusals by quest_n1::N1F2EdgeWhy; band passes recorded (per
    // eye scope pair), T1 / legacy rects, the band T1 drawn by rects / as the full conversion (shape); defects
    // (expected 0): V never reached after the arm (unreached: the frame showed today's F2-K band), a band pass or the
    // band T1 failed to record (broken); c3 samples whose interior was exact but the band differed (the in earlier
    // versions "seen"); the c3 clears twinned to the right eye
    uint64_t f2e_frames = 0, f2e_exact = 0, f2e_inplace = 0, f2e_checked = 0, f2e_passes = 0, f2e_t1rects = 0;
    uint64_t f2e_lrects = 0, f2e_band_taken = 0, f2e_band_full = 0, f2e_unreached = 0, f2e_broken = 0;
    uint64_t f2_c3_bandonly = 0, f2k_neg813_r = 0;
    // O-F2's in-place slots that wrote the band T1 at V before A (the end-to-end check: T1 at its own place against
    // the band T1 at V); full T1s of a band-checked B that hit the lossless reuse (expected 0: the sample is
    // skipped); c4 samples whose band T1 rects were cleared magenta / ran as the full conversion (c4 blind there);
    // F2-E frames while the eye windows moved since the last whole-eye frame (quest_n1::N1F2WinDirty)
    uint64_t f2e_inplace_band = 0, f2e_t1reuse = 0, f2e_c4_neg = 0, f2e_c4_full = 0, f2e_wdirty = 0;
    // (block f2ewin[...]) F2-E frames refused at the arm because the eye windows moved since the last whole-eye frame
    // (quest_n1::N1F2WinRefuse); frames (any path) not proven equal to the path without F2-E (a window move after a
    // band-T1 frame, until the next whole-eye frame: quest_n1::N1F2WinFrame); barriers recorded between band T1 scopes
    // (quest_n1::N1F2BandT1Dep); band T1 rects the clip left empty (no scope)
    uint64_t f2e_wref = 0, f2e_unproven = 0, f2e_t1deps = 0, f2e_t1clip = 0;
    // (F2-E form A, block f2eband[...], gta4_quest_n1_f2_band) merged band T1 scopes / their draws / render-area
    // pixels (bounding rectangle in image coordinates, before the tape's clamp into each eye window); merged band T4
    // scopes (live, fallback and O-F2 replay A: one per N1F2EdgeBand call) / draws / render-area pixels
    uint64_t f2eb_t1_scopes = 0, f2eb_t1_draws = 0, f2eb_t1_area = 0;
    uint64_t f2eb_t4_scopes = 0, f2eb_t4_draws = 0, f2eb_t4_area = 0;
    // (F2-E form A, O-F2 c6 = kind 7) samples whose merged band T1 / band T4 scope dropped its last draw (magenta)
    uint64_t f2eb_c6_t1 = 0, f2eb_c6_t4 = 0;
    // (GPU4 F2, block f2lite[...], gta4_quest_n1_f2_lite) walk plans timed (mode 1 / 2) and their time; frames whose
    // scans read the records / fell back to the commands (no accepted record frame, mode >= 1); commands read through
    // the records' fallback (clears, hand-offs, markers, carriers, other types); mode 2: frames compared, frames with a
    // differing answer (T1 / prev823 / after T4), the old loops' and the records' time of the three scans
    uint64_t f2lite_n = 0, f2lite_ns = 0, f2lite_frames = 0, f2lite_fb = 0, f2lite_reads = 0;
    // (F2C, block f2c[...]) live F2 frames whose T4 TAA DIRECT staged into P (the T4 hook); F2-E frames whose band
    // passes V drew into P; V's fallbacks (T4 in P, the state did not match: P -> E recovered, band into E); O-F2
    // samples whose live image was P; live F2 frames TAA DIRECT's N1 gate refused (kill switch 0, or other bits)
    uint64_t f2c_t4 = 0, f2c_band_p = 0, f2c_fb = 0, f2c_oracle_p = 0, f2c_gate = 0, f2c_fb_off = 0;
    uint64_t f2lite_cmp = 0, f2lite_bad = 0, f2lite_bad_t1 = 0, f2lite_bad_prev = 0, f2lite_bad_after = 0;
    uint64_t f2lite_old_ns = 0, f2lite_new_ns = 0;
    // (GPU7 F2N, block f2stale[...]) the NEXT frame's readers of 823 after an elided T1 (the walk's prev823 rule only
    // reads this frame's order as the next one's): walk plans run while 823's generation was left stale (checked), of
    // them frames with draws sampling it before the first resolve into it (frames: each is an exactness defect) and
    // those draws (reads); walk plans that left before the prev823 scan while it was stale (unchecked; tracking ends there) or whose T1
    // resolves another generation (genchg: the stale one is no longer tracked)
    uint64_t f2_stale_checked = 0, f2_stale_frames = 0, f2_stale_reads = 0, f2_stale_unchecked = 0, f2_stale_genchg = 0;
    std::array<uint64_t, quest_n1::kEdCount> f2e_fb{};
    // (F2-E under T4 foveation) the f2efov[...] block: frames whose T4 scope took a rate map, exact / fallbacks by
    // reason, snapped area, the O-F2 samples' rate identity (quest_n1::N1F2FovTally)
    quest_n1::N1F2FovTally f2e_fov{};
    std::array<uint64_t, quest_n1::kVdCount> f2_v{};
    std::array<std::array<uint64_t, quest_n1::kCvCount>, quest_n1::kF2CtlCount> f2_ctl{};
    // (WX0, gta4_quest_n1_whole bit 1; block wx0[...]) S0 plans of whole-eye frames with WX0 latched (whole), and what
    // their present did: 885 skipped (skip), dual kept because this image's 885 had no whole write yet (p885) / by the
    // every-N rule (every) / the window rule (win: eye windows changed, theater) / the age bound (age) / for an O-S0
    // sample or control (sample), S0 not taken there (untaken: 885 drawn alone, or nothing recorded); whole = skip +
    // p885 + every + win + age + sample + untaken. stale_shown: published refreshes that show 885 (not E) while 885's
    // periphery was stale (a skip since its last whole write) and their own T7 did not rewrite 885 whole
    // (quest_n1::N1StaleShownKind): stale_shown = all of them; stale_win = the windowed ones (S0 refused on a windowed
    // frame: T7 wrote 885 inside the eye windows only - not counted before; block wx0stale[...]); stale_shown -
    // stale_win = no T7 write of 885 (legacy LOAD publication, TAIL / S0 refusal without T7); N1EndRefresh
    uint64_t wx_whole = 0, wx_skip = 0, wx_p885 = 0, wx_every = 0, wx_win = 0, wx_age = 0, wx_sample = 0,
             wx_untaken = 0, wx_stale_shown = 0, wx_stale_win = 0;
    // (a second consumer of 885) the presenter's window paints that sample 885 while XR is active (the UI tick of
    // P1-ui; the Android window is not composited in the immersive session), and of those the ones whose image had a
    // published WX0 skip not yet followed by a published whole 885 write ( GuestOutputImage::wx0_ui_risk; a later
    // TAIL publication no longer clears it - conservative after a windowed rewrite of the centre):
    // VulkanPresenter::Wx0UiReads / Wx0UiReadStale, cumulative, read at the window reset and the log
    uint64_t wx_ui_read = 0, wx_ui_stale = 0;
    // (WX0 x O-S0, quest_n1::N1SampleTake) due O-S0 samples that waited for a comparable frame (885's periphery not
    // stale, or a whole-eye frame: os0_held) and due samples folded into one already waiting (os0_merged)
    uint64_t wx_os0_held = 0, wx_os0_merged = 0;
  } c, w0;
  double gpu_max = 0.0;
  uint64_t e_released = 0;      // E released after bit 1 cleared (cumulative)
  uint32_t s0_clear_frames = 0;  // latched frames since bit 1 was last latched (N1WantRelease)
  uint64_t xr0[quest_n1::kXwCount] = {};  // the XR tallies (quest_xr::N1OracleTotals) at the window start
  // ---- O-S0 sampling ----
  uint64_t s0_counter = 0;
  uint32_t ctl_next = 0;
  // (WX0 x O-S0) a due sample waiting for a frame whose dual write leaves E and 885 equal over the whole compared image
  // (quest_n1::N1SampleTake / N1Os0Comparable; both cadences: S0 presents and TAIL plans)
  quest_n1::N1SampleGate os0_gate{};
  // ---- the RGBA8 present pipelines: [0] today's module, [1] S0x, [2] S0t, [3..5] the NEG (c2) module of each, [6..8]
  // the BIAS (c4) module of each ----
  std::array<VkPipeline, kN1Modules> pipes{};
  std::array<bool, kN1Modules> pipe_failed{};
  const ui::vulkan::VulkanDevice* device = nullptr;
  // ---- TAIL (bit 2) ----
  quest_n1::N1Facts plan_facts{};       // the frame plan's facts (N1TailPlan; the census reads them on the same frame)
  uint64_t tail_frame_counter = 0;      // TAIL plans with bit 16 (every n-th is an O-S0 frame: legacy tail, S0 sample)
  NativeSurfaceImage shell{};           // E of the frame being recorded (layout tracked while armed; TAA / resolves)
  VkImage shell_image = VK_NULL_HANDLE;  // the E the shell's lifetime_id belongs to
  NativeSurfaceImage debt_shell{};      // the A11 debt's E (a past frame's), sampled in SHADER_READ_ONLY only
  VkImage debt_shell_image = VK_NULL_HANDLE;
  quest_n1::N1DebtRec debt{};           // recorded by a TAIL frame's A11, paid (or lost) at the next frame start
  VkImage debt_eye = VK_NULL_HANDLE;
  VkImageView debt_view = VK_NULL_HANDLE;
  NativeSurfaceAspectContent debt_content{};
  uint64_t debt_materialized_serial = 0;
  // ---- F2's census sources (NfgPlanFrame -> N1F2CensusPlan; consumed by the census of the same frame) ----
  bool f2_pending = false;
  quest_n1::NdN1Reason f2_t1 = quest_n1::kRsOk;
  uint32_t f2_lazy823 = 0;
  // ---- F2 (bit 4; quest/n1/n1_f2.inc) ----
  using DescIndices = decltype(NativeCommand::texture_descriptor_indices);
  // the parts of F2's lazy-T1 rule, counted apart (the rule itself is unchanged)
  enum : uint32_t {
    kF2LazyResolve823 = 0,     // a resolve into 823's generation after T1
    kF2LazySample823,          // a draw (other than T4) sampling 823 after T1
    kF2LazyWrite813Handle,     // a draw in (T1, T4) whose colour / depth target is 813's surface (handle)
    kF2LazyWrite813Address,    // ... matching 813 by EDRAM address only (another handle)
    kF2LazyClear813,           // a clearing resolve in (T1, T4) whose source matches 813
    kF2LazyParts
  };
  static constexpr const char* kF2LazyPartNames[kF2LazyParts] = {"r823", "s823", "w813h", "w813a", "c813"};
  struct F2Walk {  // the walk plan of one frame (PrepareFrameTextures) and T4's two descriptor assignments
    uint32_t frame = UINT32_MAX;
    quest_n1::NdN1Reason reason = quest_n1::kRsOff;
    size_t t4_index = SIZE_MAX, t1_index = SIZE_MAX;
    uint32_t stage = 0;
    NativeSurfaceImage* s813 = nullptr;
    bool alt_ok = false;
    VkImageView view813 = VK_NULL_HANDLE, leg_view = VK_NULL_HANDLE;
    uint32_t alt_page = UINT32_MAX, alt_copy = 0, leg_page = UINT32_MAX, leg_copy = 0;
    DescIndices alt_tex{}, alt_smp{}, leg_tex{}, leg_smp{};
    uint64_t alt_image_epoch = 0, alt_sampler_epoch = 0, leg_image_epoch = 0, leg_sampler_epoch = 0;
    // the compact shared key's identity of each assignment (equal ids carry equal index arrays: the alt one is fresh)
    uint64_t leg_binding_id = 0, alt_binding_id = 0;
    // gta4_quest_composite_filter as the plan read it, T4's pixel shader, the family the pipeline takes
    // (quest_f2fam::PixelOverrideSelected)
    uint32_t filter = UINT32_MAX;
    const NativeShader* ps = nullptr;
    bool override_family = false;
    // (F2-K) gta4_quest_n1_f2_key as the walk plan read it; 813's writer serial / image / view noted when T1 was
    // deferred (key_noted)
    bool key_rule = false, key_noted = false;
    bool key_foreign = false;  // the walk forgave a foreign-key write this frame
    uint64_t key_serial = 0;
    VkImage key_image = VK_NULL_HANDLE;
    VkImageView key_view = VK_NULL_HANDLE;
    uint64_t t1_gen = 0;  // (GPU7 F2N) T1's destination generation (823), 0 = no T1 found
  } f2w;
  uint32_t f2k_logged = 0;  // (F2-K) the first foreign / equal-key offenders logged (16 per process)
  // the arm guard saw a mismatch once: the key rule stays OFF for this process (quest_n1::N1F2KeyLatch; the
  // line prints latched=1, run_validate FAILs guard / late > 0)
  bool f2k_latched = false;
  uint64_t f2lite_max_ns = 0;   // (GPU4 F2) the window's longest walk plan (reset with the window)
  // (GPU7 F2N) 823's generation whose T1 was elided at the last live arm and not refreshed since (0 = none): the next
  // walk plans count its readers before the first resolve into it (f2stale[...])
  uint64_t f2_stale_gen = 0;
  uint32_t f2lite_logged = 0;   // (GPU4 F2) mode-2 mismatches logged (at most 8 per process)
  struct F2Oracle {  // O-F2's scratch pair and readback (one sample in flight)
    uint32_t cxMode=0;
    bool cxP=false,cxIn=false,cxLive=false;
    nd_dr::Image a, b;
    NativeUploadBuffer buffer;
    bool coherent = false, pending = false;
    uint32_t slot = 0, w = 0, h = 0, eyes = 0;
    uint32_t e_eyes = 0;  // E's window copied too (parts 4 / 5), by eye
    uint32_t e_wmask = 0xFu;  // T4's colour write mask (VK component bits) for E's compare (N1F2MaskUnwritten)
    VkDeviceSize part = 0;
    uint8_t kind = 0;
    bool override_family = false;  // the family HdrTap patched on the sampled frame
    std::array<quest_n1::N1F2Rect, 2> win{};
    uint64_t frame = 0;
    bool strict = false;  // judged by quest_n1::N1F2JudgeStrict (gta4_quest_n1_f2_edge set / an F2-E frame)
    // (F2-E under foveation) the sample's rate identity verdict (quest_n1::N1F2RateJudge; kRidCount = not an F2-E
    // sample) and the rates of E's T4 scope / replay A / replay B, logged with the compare
    uint8_t rid = quest_n1::kRidCount;
    quest_n1::N1F2Rate rate_e{}, rate_a{}, rate_b{};
    uint8_t c6 = 0;  // (F2-E form A c6, kind 7: N1Frame::f2_c6_done - 0: no merged scope dropped its draw, vacuous)
    // (GPU7 F2N FAIL record, gta4_quest_n1_f2_rec) 813 of both eyes copied raw after the A / B / E parts: its extent,
    // the part size, the eyes copied and the cvar as the sample read it; records logged this session
    uint32_t w813 = 0, h813 = 0, rec_eyes = 0, rec = 0;
    VkDeviceSize part813 = 0, rec_base = 0;
    uint32_t rec_logged = 0;
  } f2o;
  bool f2_failed = false;            // the HdrTap pipeline failed: F2 off until the cvar changes
  uint64_t f2_live_count = 0;        // live F2 frames (the O-F2 sample period)
  uint32_t f2_ctl_next = 0;          // the next O-F2 control (c1, c2 in turn)
  uint32_t f2_c6_next = 0;           // (F2-E form A) c6's side under mode 3: band T1 / band T4 in turn
  uint32_t f2_imax = 0, f2_bmax = 0;  // O-F2's largest interior / band difference in the window
  NativeRenderingTarget f2_target{};  // T4's redirected target of this frame (O-F2's replays)
  bool f2_target_ok = false;
  std::array<quest_n1::N1F2Rect, 2> f2_win{};  // the eye windows N1F2PushEdge saw (O-F2's compare rects)
  // (F2-E) the legacy band rects drawn into E this frame (O-F2's A replays them); the whole image on a fallback
  std::array<VkRect2D, quest_n1::kN1F2EdgeMaxRects> f2e_rects{};
  uint32_t f2e_n = 0;
  // the plan's T1 rects of this frame (0 on a fallback); the eye-window history of F2-E (N1TailPlan:
  // quest_n1::N1F2WinFrame - the windows moved since the last whole-eye frame, a band T1 since then, unproven)
  std::array<VkRect2D, quest_n1::kN1F2EdgeMaxRects> f2e_t1{};
  uint32_t f2e_t1n = 0;
  quest_n1::N1F2WinHist f2e_win{};
  uint64_t f2e_win_serial = 0;  // (the window serial N1TailPlan last saw: quest_n1::N1F2WinGap)
};

// (F2C) TAA DIRECT's N1 condition for this frame (the T4 hook and the windowed resolve's area check, nd_taa.inc).
bool Gta4NativeGraphicsSystem::N1TaaDirectOk() const { return quest_n1::N1TaaDirectBits(n1_bits_, n1_f2_taa_); }

// NfgLatch (once per present, after N3Latch): gta4_quest_n1 -> n1_bits_.
void Gta4NativeGraphicsSystem::N1Latch(uint32_t submitted_frame) {
  uint32_t cvar = REXCVAR_GET(gta4_quest_n1);
  if (!n1_) [[likely]] {
    if (!cvar) {
      n1_bits_ = 0;
      return;
    }
    n1_ = std::make_shared<N1State>();
  }
  N1State& s = *n1_;
  if (s.latched_frame == submitted_frame) return;
  s.latched_frame = submitted_frame;
  ++s.c.frames;
  // Read once per latched frame. Keep S0 and TAIL cadences unchanged in O-F2 mode.
  s.cxTaped=s.cxNoWin=s.cxExact=false;
  s.cxScene=VK_NULL_HANDLE; s.cxView=VK_NULL_HANDLE; s.cxCb=VK_NULL_HANDLE;
  uint32_t requested=0;
#if REX_PLATFORM_ANDROID
  char knob[PROP_VALUE_MAX]={};
  if (__system_property_get("debug.gta4.cxf2",knob)==1 && knob[0]>='1' && knob[0]<='3')
    requested=uint32_t(knob[0]-'0');
#endif
  const bool drain=s.cxMode!=0 && s.f2_stale_gen && cvar==3u && !requested;
  const bool accept=requested && cvar==3u && !REXCVAR_GET(gta4_quest_n1_f2_key) &&
      !REXCVAR_GET(gta4_quest_n1_f2_edge) && !REXCVAR_GET(gta4_quest_n1_f2_lite) &&
      !REXCVAR_GET(gta4_quest_n1_f2_band);
  s.cxMode=accept?requested:(drain?4u:0u);
  if (requested && !accept) ++s.c.cxDenied;
  ++s.c.cxModes[s.cxMode];
  if (s.cxMode) cvar|=4u;

  if (cvar != s.cvar) {
    NfgLog(fmt::format("n1 gta4_quest_n1 {:#x} ({}) -> {:#x} ({})", s.cvar, quest_n1::N1BitsText(s.cvar), cvar,
                       quest_n1::N1BitsText(cvar)));
    if (!s.cvar) N1WindowReset();  // (an off period must not leak into the first armed window)
    s.cvar = cvar;
    s.tripped = 0;
    s.f2_failed = false;  // (a failed HdrTap pipeline latches F2 off until the cvar changes)
    if (nfg_) nfg_->trip.Reset();
  }
  s.n = std::max<uint32_t>(1u, REXCVAR_GET(gta4_quest_n1_n));
  if (s.cxMode==2 || s.cxMode==3) s.n=4;
  s.variant = std::min<uint32_t>(REXCVAR_GET(gta4_quest_n1_variant), quest_n1::kN1VarCount - 1u);
  const bool have_ts = !(cvar & quest_n1::kN1Gpu) || (nfg_ && NfgTripInit());
  const quest_n1::N1Latched out =
      quest_n1::N1Latch(cvar, quest_n1::kN1Built, nfg_ && quest_nfg::CeilDirty(nfg_->want) != 0, have_ts,
                        s.tripped != 0, nfg_ && nfg_->want != 0);  // (clean ceiling)
  if (out.refused != s.refused) {
    std::string why;
    for (uint32_t r = 0; r < quest_n1::kLrCount; ++r)
      if (out.refused[r])
        why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_n1::kN1LatchRefuseNames[r],
                           quest_n1::N1BitsText(out.refused[r]));
    NfgLog(fmt::format("n1 refused: [{}] -> bits {:#x} ({})", why.empty() ? "-" : why, out.bits,
                       quest_n1::N1BitsText(out.bits)));
    s.refused = out.refused;
  }
  s.bits = out.bits;
  n1_bits_ = out.bits;
  {  // (F2C) gta4_quest_n1_f2_taa, latched with the bits (quest_n1::N1TaaDirectBits)
#if REX_PLATFORM_ANDROID
    const bool quest3s = ::quest_xr::menu::Quest3sProfile();  // (Q3S-PROF: F2C off under the 3S profile, quest_menu.h)
#else
    const bool quest3s = false;
#endif
    const bool f2_taa = REXCVAR_GET(gta4_quest_n1_f2_taa) != 0 && !quest3s;
    if (f2_taa != n1_f2_taa_) [[unlikely]]
      NfgLog(fmt::format("n1 gta4_quest_n1_f2_taa {} -> {} (F2 with TAA DIRECT {})", n1_f2_taa_ ? 1 : 0, f2_taa ? 1 : 0,
                         f2_taa ? "allowed" : "refused"));
    n1_f2_taa_ = f2_taa;
    // the F2-E cvars with the bits: read after gta4_quest_n1 above, so with the menu's order (ON: edge 1 before n1
    // 7; OFF: n1 only) a frame that latched bit 4 always sees the edge its row wrote
    s.f2_edge_cvar = REXCVAR_GET(gta4_quest_n1_f2_edge);
    s.f2_band_cvar = REXCVAR_GET(gta4_quest_n1_f2_band);
  }
  {  // (WX0) gta4_quest_n1_whole, latched with the bits (needs S0; a trip / ceiling dropping S0 drops it)
    const uint32_t whole_cvar = REXCVAR_GET(gta4_quest_n1_whole);
    const uint32_t whole = quest_n1::N1WholeLatch(whole_cvar, s.bits);
    if (whole_cvar != s.whole_cvar || whole != s.whole) [[unlikely]] {
      NfgLog(fmt::format("n1 gta4_quest_n1_whole {:#x} -> {:#x} latched {:#x} -> {:#x}{}", s.whole_cvar, whole_cvar,
                         s.whole, whole, (whole_cvar & ~quest_n1::kN1WholeBuilt) ? " (bits 2 / 4 not built)" : ""));
      s.whole_cvar = whole_cvar;
      s.whole = whole;
    }
    s.whole_every = REXCVAR_GET(gta4_quest_n1_whole_885_every);
    s.whole_age_max = REXCVAR_GET(gta4_quest_n1_whole_age_max);
  }
  s.s0_clear_frames = (s.bits & quest_n1::kN1S0) ? 0u : std::min<uint32_t>(s.s0_clear_frames + 1u, 1u << 30);
  // the RGBA8 present pipelines this latch can use are built here, not at the first S0 present / the first c2 sample
  // mid-lap (a synchronous compile on the recorder thread); one cached-handle test per latch after.
  if (s.bits & quest_n1::kN1S0) [[unlikely]] {
    N1PresentPipeline(s.variant);
    if (s.bits & quest_n1::kN1Neg) {
      N1PresentPipeline(s.variant + kN1NegModule);
      N1PresentPipeline(s.variant + kN1BiasModule);
    }
  }
}

// The frame callback, when S0 is not wanted: E of the mailbox image goes once bit 1 has been clear for a mailbox cycle
// (kN1ReleaseFrames latched frames > the 3 mailbox images; every image's E is released at its next refresh).
bool Gta4NativeGraphicsSystem::N1WantRelease() const {
  constexpr uint32_t kN1ReleaseFrames = 8;
  return n1_ && n1_->s0_clear_frames >= kN1ReleaseFrames;
}
void Gta4NativeGraphicsSystem::N1NoteReleased() {
  if (n1_) ++n1_->e_released;
}

// The frame callback, before quest_stereo::BeginFrame: whether this frame wants E of the mailbox image refreshed now
// (S0 latched and XR active); the callback then has the refresh context create it (EnsureEyeCompanion) and hands it
// over (N1SetEye). Resets the frame's state every frame.
bool Gta4NativeGraphicsSystem::N1WantEye() {
  n1_frame_ = N1Frame{};
  // (F2: never a pointer into an earlier frame's commands - the record loop compares them by address)
  n1_f2_cmd_ = nullptr, n1_f2_t4_ = nullptr;
  n1_f2_v_ = SIZE_MAX;
  if (!(n1_bits_ & quest_n1::kN1S0)) [[likely]]
    return false;
#if REX_PLATFORM_ANDROID
  n1_frame_.xr = quest_xr::Active();
#endif
  return n1_frame_.xr;
}
void Gta4NativeGraphicsSystem::N1SetEye(VkImage eye, VkImageView view, bool layout_valid, bool periphery_valid,
                                        bool created, uint32_t width, uint32_t height) {
  N1State& s = *n1_;
  if (!eye || !view) return;
  (void)width;
  (void)height;
  if (created) ++s.c.e_created;  // (e_bytes: the presenter's live count, VulkanPresenter::EyeCompanionBytes)
  n1_frame_.eye = eye;
  n1_frame_.view = view;
  n1_frame_.layout_valid = layout_valid;
  n1_frame_.periphery_valid = periphery_valid && layout_valid;
}
// (WX0) the frame callback, every N1WantEye frame: the mailbox image's P885 state (presenter.h GuestOutputImage
// out_periphery_valid_ / out_periphery_stale_, quest_n1::N1OutState).
void Gta4NativeGraphicsSystem::N1SetOut(bool out_periphery_valid, bool out_periphery_stale, uint32_t out_age,
                                        uint32_t out_wholes) {
  n1_frame_.out_valid = out_periphery_valid;
  n1_frame_.out_stale = out_periphery_stale;
  n1_frame_.out_age = out_age;
  n1_frame_.out_wholes = out_wholes;
}

// RecordNativeFrame's present site, before RecordPresent: S0's facts; a target when S0 may run (RecordPresent then
// checks output_mode and the pipeline). Sample frames (bit 16) take the dual write; controls (bit 32) their damage.
Gta4NativeGraphicsSystem::N1PresentTarget* Gta4NativeGraphicsSystem::N1PlanPresent(VkCommandBuffer command_buffer,
                                                                                 bool temporal, bool hdr_output,
                                                                                 bool uses_presenter, bool diag,
                                                                                 uint32_t width, uint32_t height,
                                                                                 N1PresentTarget& target) {
  N1State& s = *n1_;
  target = N1PresentTarget{};
  quest_n1::N1Facts f;
  f.bits = s.bits;
  f.xr_active = n1_frame_.xr;
  f.ceiling = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0;  // (a clean ceiling keeps TAIL)
  f.tripped = s.tripped != 0;
  f.hdr_output = hdr_output;
  f.output_mode = 0x4Cu;  // (RecordPresent checks the real output_mode)
  f.temporal = temporal;
  f.uses_presenter = uses_presenter;
  f.diag = diag;
#if REX_PLATFORM_ANDROID
  const uint32_t ring = quest_xr::N1RingCheck(width, height);
  f.extent_mismatch = ring == 1u;
  f.g3 = ring == 2u;
  uint64_t serial = 0;
  const uint32_t win_bits_raw = quest_stereo::NdEyeWindowFrame(command_buffer, &serial);
  f.whole_eye = !(win_bits_raw & 1u);
  // (WX0) serial 0 = no window record this frame: N1DualWrite then sees bits 0 = not a confirmed whole frame (dual
  // kept, counted win=); f.whole_eye keeps today's rule
  // (WX0 x) and only on a SCHEDULED whole frame: the first theater / eye_window 0 frame has the same bits 2 as the
  // periodic refresh (EyeWindow refused, the old windows kept), so it gets bits 0 -> dual (win=)
  const uint32_t win_bits = serial && f.whole_eye && quest_stereo::NdWx0Scheduled(command_buffer, serial) ? win_bits_raw : 0u;
#else
  (void)command_buffer;
  (void)width;
  (void)height;
  f.extent_mismatch = true;
  const uint32_t win_bits = 0u;
#endif
  f.have_eye = n1_frame_.eye != VK_NULL_HANDLE;
  f.periphery_valid = n1_frame_.periphery_valid;
  n1_frame_.whole = f.whole_eye;
  ++s.c.presents;
  const quest_n1::NdN1Reason why = quest_n1::N1DecideS0(f);
  if (why != quest_n1::kRsOk) {
    ++s.c.refuse[why];
#if REX_PLATFORM_ANDROID
    // (Q3S PHASE A, quest/stereo/q3s_phase_logic.h) E's periphery is revalidated only by a real whole-eye frame: ask for
    // one (a no-op unless debug.gta4.q3s_whole routes the scheduled refreshes)
    if (why == quest_n1::kRsPeripheryInit) [[unlikely]] quest_stereo::Q3sWholeAsk(quest_stereo::kQ3sAskPeriphery);
#endif
    return nullptr;
  }
  target.eye = n1_frame_.eye;
  target.view = n1_frame_.view;
  target.layout_valid = n1_frame_.layout_valid;
  target.dual = f.whole_eye;
  // (WX0, gta4_quest_n1_whole bit 1) a whole-eye frame drops the 885 half once this image's 885 had a whole write (P885);
  // an O-S0 sample below sets dual again
  if (f.whole_eye && (s.whole & quest_n1::kN1WholeWx0)) [[unlikely]] {
    ++s.c.wx_whole;
    quest_n1::N1OutView ov;
    ov.valid = n1_frame_.out_valid;
    ov.age = n1_frame_.out_age;
    ov.wholes = n1_frame_.out_wholes;
    const quest_n1::N1DualWhy dw = quest_n1::N1DualWrite(true, true, ov, win_bits, s.whole_every, s.whole_age_max);
    n1_frame_.wx_why = uint8_t(dw);
    target.dual = dw != quest_n1::kDwSkip;
  }
  // 0 today's module, 1 S0x, 2 S0t (+ kN1NegModule: the c2 module of that variant, + kN1BiasModule: its c4 module)
  uint32_t module = s.variant;
  uint8_t sample = 0;
  // with TAIL latched the S0 samples are TAIL's oracle frames (N1TailPlan: every n-th TAIL plan runs the legacy tail
  // with S0 instead), not every n-th S0 present (those are rare under TAIL: whole-eye frames and refusals) (WX0 x O-S0)
  // the S0 cadence waits for a comparable frame (quest_n1::N1SampleTake: whole-eye, or this image's 885 periphery not
  // stale); TAIL's cadence was gated in N1TailPlan
  const bool tail_cadence = (s.bits & quest_n1::kN1Tail) != 0;
  if ((s.bits & quest_n1::kN1Oracle) &&
      (tail_cadence ? n1_frame_.force_sample
                    : quest_n1::N1SampleTake(s.os0_gate, (++s.s0_counter % s.n) == 0,
                                             quest_n1::N1Os0Comparable(f.whole_eye, n1_frame_.out_stale),
                                             &s.c.wx_os0_held, &s.c.wx_os0_merged))) {
    sample = 1;
    if (s.bits & quest_n1::kN1Neg) {
      // c1 shift, c2 dither x4, c3 stale E (only when E holds an earlier picture), c4 half-code bias
      static constexpr uint8_t kKinds[4] = {2, 3, 4, 5};
      sample = kKinds[s.ctl_next++ % 4u];
      if (sample == 4 && !n1_frame_.layout_valid) sample = 2;
      if (sample == 3) module += kN1NegModule;
      if (sample == 5) module += kN1BiasModule;
      if (sample == 4) target.skip_e = true;
    }
    target.dual = true;
  }
  target.pipeline = N1PresentPipeline(module);
  if (!target.pipeline) {
    ++s.c.refuse[quest_n1::kRsRefused];
    return nullptr;
  }
  n1_frame_.sample = quest_n1::N1SampleByte(sample, s.variant);
  return &target;
}

// After RecordPresent: the counters and what the refresh hands to the presenter (N1EndRefresh). target = nullptr: S0
// did not plan this present (bit clear / refused before RecordPresent); recorded = RecordPresent returned true.
void Gta4NativeGraphicsSystem::N1AfterPresent(bool recorded, const N1PresentTarget* target) {
  n1_frame_.after_present = true;  // (F2's present-site check, N1F2Presented)
  // (WX0) 885 written on a whole-eye frame by RecordPresent's own T7 (the dual write, or 885 alone when S0 was not taken
  // there): a whole write (P885 once published). (stale_shown: N1EndRefresh, where the publication is known)
  const bool wx_whole_write = n1_frame_.whole && recorded && target && target->out_written;
  if (wx_whole_write) n1_frame_.out_whole = true;
  if (n1_frame_.wx_why != 0xFFu) [[unlikely]] {
    N1State::Counters& c = n1_->c;
    if (!target || !recorded || !target->taken) ++c.wx_untaken;
    else if (target->out_written) {
      if (n1_frame_.wx_why == quest_n1::kDwP885) ++c.wx_p885;
      else if (n1_frame_.wx_why == quest_n1::kDwEvery) ++c.wx_every;
      else if (n1_frame_.wx_why == quest_n1::kDwWindow) ++c.wx_win;
      else if (n1_frame_.wx_why == quest_n1::kDwAge) ++c.wx_age;
      else ++c.wx_sample;  // (kDwSkip planned, the O-S0 sample / control set dual again)
    } else if (target->e_written) {
      ++c.wx_skip;
      n1_frame_.out_skipped = true;
    } else {
      ++c.wx_untaken;  // (no 885, no E: not reachable with dual cleared - RecordPresent draws E when taken)
    }
  }
  if (!target || !recorded || !target->taken) {
    if (target) {
      ++n1_->c.refuse[target->reason != quest_n1::kRsOk && target->reason != quest_n1::kRsOff ? target->reason
                                                                                              : quest_n1::kRsRefused];
    }
    n1_frame_.sample = 0;
    n1_frame_.out_written |= recorded;  // (T7 wrote 885 alone)
    return;
  }
  N1State& s = *n1_;
  const N1PresentTarget& t = *target;
  ++s.c.take_s0;
  if (t.dual) ++s.c.dual;
  if (n1_frame_.whole) ++s.c.whole;
  if (quest_n1::N1OutputModeDitherOff(t.output_mode)) ++s.c.dither_off;
  if (t.e_written) ++s.c.e_written;
  if (n1_frame_.sample) ++s.c.samples[n1_frame_.sample & 7u];
  n1_frame_.taken = true;
  n1_frame_.e_written = t.e_written;
  n1_frame_.out_written |= t.out_written;
}

// The frame callback's release (in the same vkCmdPipelineBarrier as 885's, inside the stereo frame): E -> the guest
// output's internal layout when this frame wrote it. Returns false when there is nothing to release.
// src_stages: the barrier's source stages for E (OR-ed into the call's srcStageMask).
bool Gta4NativeGraphicsSystem::N1ReleaseBarrier(VkImageMemoryBarrier& barrier, VkPipelineStageFlags& src_stages) const {
  if (quest_n1::N1TailShowsE(n1_frame_.tail)) [[unlikely]] {
    // TAIL: E from the layout its last writer / reader left it in (COLOR_ATTACHMENT after the HUD,
    // SHADER_READ_ONLY after the late frontbuffer resolve sampled it) to the guest output's internal layout
    NativeSurfaceImage& shell = n1_->shell;
    const VkImageLayout from = shell.layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                                                                         : shell.layout;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(from, VK_IMAGE_ASPECT_COLOR_BIT);
    barrier = VkImageMemoryBarrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = sync.access;
    barrier.dstAccessMask = ui::vulkan::VulkanPresenter::kGuestOutputInternalAccessMask;
    barrier.oldLayout = from;
    barrier.newLayout = ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = n1_frame_.eye;
    barrier.subresourceRange = ui::vulkan::util::InitializeSubresourceRange();
    src_stages = sync.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    shell.layout = ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout;
    return true;
  }
  if (!n1_frame_.e_written) [[likely]]
    return false;
  src_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  barrier = VkImageMemoryBarrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  barrier.dstAccessMask = ui::vulkan::VulkanPresenter::kGuestOutputInternalAccessMask;
  barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  barrier.newLayout = ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = n1_frame_.eye;
  barrier.subresourceRange = ui::vulkan::util::InitializeSubresourceRange();
  return true;
}

// The frame callback, after the release: what this refresh did with E (applied by the presenter after the submit).
// presenter_written = the refresh publishes (T7 / S0 recorded, or a legacy uses_presenter draw). 885 written without E
// (out_only) ends E's periphery validity (n1_logic.h N1EyeState: E would hold an older periphery than 885).
// Returns false while N1 was never enabled (no E exists: the context keeps its empty EyeRefresh); the caller passes the
// outputs to VulkanGuestOutputRefreshContext::SetEyeRefresh.
bool Gta4NativeGraphicsSystem::N1EndRefresh(bool presenter_written, bool& e_written, bool& out_only, bool& whole,
                                            bool& show_eye, bool& e_damaged, uint8_t& sample, uint8_t& tag,
                                            bool& out_whole, bool& out_skipped) const {
  if (!n1_) [[likely]]
    return false;
  // (WX0) 885 written whole / skipped on a whole-eye frame (the presenter's P885 state, quest_n1::N1OutState). TAIL
  // frames never write 885 by T7 and are never whole-eye frames.
  out_whole = n1_frame_.out_whole;
  out_skipped = n1_frame_.out_skipped;
  if (quest_n1::N1TailShowsE(n1_frame_.tail)) [[unlikely]] {
    // TAIL: E's window written by T4 / TAA / HUD; never a whole-eye frame (refused there), never a sample. T4's
    // draw never recorded: not shown (the present site refused the publication), E damaged.
    const quest_n1::N1TailRefreshOut o =
        quest_n1::N1TailRefresh(n1_frame_.tail, n1_frame_.tail_presented,
                                n1_frame_.tail_published && presenter_written, !n1_frame_.t4_drawn);
    e_written = o.e_written;
    out_only = false;
    whole = false;
    show_eye = o.show_eye;
    e_damaged = o.e_damaged;
    sample = 0;
    tag = quest_n1::N1RefreshTag(o.show_eye, false);  // (the capture's proof of a TAIL frame)
    N1CountStaleShown(presenter_written, o.show_eye);
    return true;
  }
  e_written = n1_frame_.e_written;
  out_only = !n1_frame_.e_written && (n1_frame_.out_written || (presenter_written && !n1_frame_.taken));
  whole = n1_frame_.whole;
  // the publication shows E when S0 ran (a c3 sample: the check reads E's previous picture, the eye sees 885)
  show_eye = n1_frame_.taken && (n1_frame_.e_written || (n1_frame_.sample & 7u) == 4u);
  // a c2 / c4 sample drew E with the dither x4 / bias module: never shown, and its periphery must not be shown later
  e_damaged = (n1_frame_.sample & 7u) == 3u || (n1_frame_.sample & 7u) == 5u;
  sample = n1_frame_.sample;
  tag = quest_n1::N1RefreshTag(false, whole);
  N1CountStaleShown(presenter_written, show_eye);
  return true;
}

// (WX0) the risky publications: a published refresh that shows 885 (not E) while 885's periphery is stale (a WX0 skip
// since its last whole write; the image's state at the frame start) and whose own T7 did not rewrite 885 whole (none,
// or a windowed T7 inside the eye windows only: stale_win) - what a layer rect grown in flight would show. Counted
// only; the age bound limits how old it is.
void Gta4NativeGraphicsSystem::N1CountStaleShown(bool presenter_written, bool show_eye) const {
  const quest_n1::N1StaleKind k = quest_n1::N1StaleShownKind(n1_frame_.out_stale, presenter_written, show_eye,
                                                              n1_frame_.out_written, n1_frame_.whole);
  if (k != quest_n1::kSsNone) [[unlikely]] {
    ++n1_->c.wx_stale_shown;
    if (k == quest_n1::kSsWindowed) ++n1_->c.wx_stale_win;
  }
}

// The RGBA8 present pipeline of a module (0 today's hdr_present_ps, 1 S0x, 2 S0t, 3 NEG, 4 NEG + S0x, 5 NEG + S0t,
// 6 BIAS, 7 BIAS + S0x, 8 BIAS + S0t):
// the legacy present pipeline's state with an R8G8B8A8_UNORM attachment (GetOrCreateHDRPresentPipeline is not keyed
// and stays as it is).
VkPipeline Gta4NativeGraphicsSystem::N1PresentPipeline(uint32_t module) {
  N1State& s = *n1_;
  if (module >= kN1Modules) return VK_NULL_HANDLE;
  if (s.pipes[module]) return s.pipes[module];
  if (s.pipe_failed[module]) return VK_NULL_HANDLE;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  // (not ready yet - e.g. the latch's warm before the first present: no sticky failure, tried again later)
  if (!vulkan_device || !resolve_conversion_pipeline_layout_) return VK_NULL_HANDLE;
  s.pipe_failed[module] = true;
  if (module && !::quest_nd::kN1PresentSpvValid) return VK_NULL_HANDLE;
  s.device = vulkan_device;
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const uint32_t* words = gta4_native_hdr_present_ps;
  size_t bytes = sizeof(gta4_native_hdr_present_ps);
  if (module == 1) {
    words = ::quest_nd::kN1PresentS0xPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentS0xPsSpv);
  } else if (module == 2) {
    words = ::quest_nd::kN1PresentS0tPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentS0tPsSpv);
  } else if (module == 3) {
    words = ::quest_nd::kN1PresentNegPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentNegPsSpv);
  } else if (module == 4) {
    words = ::quest_nd::kN1PresentNegS0xPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentNegS0xPsSpv);
  } else if (module == 5) {
    words = ::quest_nd::kN1PresentNegS0tPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentNegS0tPsSpv);
  } else if (module == 6) {
    words = ::quest_nd::kN1PresentBiasPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentBiasPsSpv);
  } else if (module == 7) {
    words = ::quest_nd::kN1PresentBiasS0xPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentBiasS0xPsSpv);
  } else if (module == 8) {
    words = ::quest_nd::kN1PresentBiasS0tPsSpv;
    bytes = sizeof(::quest_nd::kN1PresentBiasS0tPsSpv);
  }
  VkShaderModule vertex_shader =
      gpu_labels::CreateShader(vulkan_device, fullscreen_cw_vs, sizeof(fullscreen_cw_vs), "GTA4/fullscreen_cw_vs");
  VkShaderModule pixel_shader = gpu_labels::CreateShader(vulkan_device, words, bytes, "GTA4/n1_present_ps");
  if (!vertex_shader || !pixel_shader) {
    if (vertex_shader) dfn.vkDestroyShaderModule(device, vertex_shader, nullptr);
    if (pixel_shader) dfn.vkDestroyShaderModule(device, pixel_shader, nullptr);
    NfgLog(fmt::format("n1 present pipeline {}: shader module failed", module));
    return VK_NULL_HANDLE;
  }
  std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex_shader;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = pixel_shader;
  stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vertex_input{};
  vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  VkPipelineInputAssemblyStateCreateInfo input_assembly{};
  input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport_state{};
  viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewport_state.viewportCount = 1;
  viewport_state.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rasterization{};
  rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rasterization.polygonMode = VK_POLYGON_MODE_FILL;
  rasterization.cullMode = VK_CULL_MODE_NONE;
  rasterization.frontFace = VK_FRONT_FACE_CLOCKWISE;
  rasterization.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{};
  multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState color_attachment{};
  color_attachment.colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo color_blend{};
  color_blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  color_blend.attachmentCount = 1;
  color_blend.pAttachments = &color_attachment;
  const std::array<VkDynamicState, 2> dynamic_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic_state{};
  dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamic_state.dynamicStateCount = uint32_t(dynamic_states.size());
  dynamic_state.pDynamicStates = dynamic_states.data();
  const VkFormat destination_format = ui::vulkan::VulkanPresenter::kEyeCompanionFormat;
  VkPipelineRenderingCreateInfo rendering_info{};
  rendering_info.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
  rendering_info.colorAttachmentCount = 1;
  rendering_info.pColorAttachmentFormats = &destination_format;
  VkGraphicsPipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipeline_info.pNext = &rendering_info;
  pipeline_info.stageCount = uint32_t(stages.size());
  pipeline_info.pStages = stages.data();
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterization;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pColorBlendState = &color_blend;
  pipeline_info.pDynamicState = &dynamic_state;
  pipeline_info.layout = resolve_conversion_pipeline_layout_;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult result =
      dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &pipeline_info, nullptr, &pipeline);
  dfn.vkDestroyShaderModule(device, pixel_shader, nullptr);
  dfn.vkDestroyShaderModule(device, vertex_shader, nullptr);
  if (result != VK_SUCCESS) {
    NfgLog(fmt::format("n1 present pipeline {}: vkCreateGraphicsPipelines {}", module, int32_t(result)));
    return VK_NULL_HANDLE;
  }
  native_pipeline_cache_generation_.fetch_add(1, std::memory_order_release);
  s.pipe_failed[module] = false;
  s.pipes[module] = pipeline;
  return pipeline;
}

// Bit 8, RecordNativeFrame's present site: the TAIL / F2 dry run with the facts this build sources. a11_took = A11
// deferred this frame's frontbuffer resolve (the shape TAIL needs: no a11_predict refusal).
void Gta4NativeGraphicsSystem::N1Census(VkCommandBuffer command_buffer, bool temporal, bool hdr_output,
                                        bool uses_presenter, bool diag, bool a11_took, uint32_t width,
                                        uint32_t height) {
  N1State& s = *n1_;
  quest_n1::N1Facts f;
  f.bits = s.bits;
  f.xr_active = n1_frame_.xr || !(s.bits & quest_n1::kN1S0);  // (a census-only run: XR state as S0 would see it)
#if REX_PLATFORM_ANDROID
  f.xr_active = quest_xr::Active();
  const uint32_t ring = quest_xr::N1RingCheck(width, height);
  f.extent_mismatch = ring == 1u;
  f.g3 = ring == 2u;
  uint64_t serial = 0;
  const uint32_t win = quest_stereo::NdEyeWindowFrame(command_buffer, &serial);
  f.whole_eye = !(win & 1u);
  f.window_changed = (win & 8u) != 0;
#else
  (void)command_buffer;
  (void)width;
  (void)height;
#endif
  f.ceiling = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0;  // (a clean ceiling keeps TAIL)
  f.tripped = s.tripped != 0;
  f.hdr_output = hdr_output;
  f.temporal = temporal;
  f.uses_presenter = uses_presenter;
  f.diag = diag;
  f.have_eye = true;  // (a dry run: E would exist)
  f.periphery_valid = true;
  f.composite = NdFinalCompositeIndex() != SIZE_MAX;
  f.a11_predict = !a11_took;
  f.flash_guard = REXCVAR_GET(gta4_quest_present_flash_guard) == 2u || REXCVAR_GET(gta4_quest_present_stale_guard) != 0u;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  f.two_queue = vulkan_device && vulkan_device->has_native_offscreen_queue();
  // the frame plan's sourced facts: extra_813 (the scan after T4) and t4_shared_scope (T4 does not overwrite its
  // destination); F2's T1 shape / exponent from the NFG plan of this frame (gta4_quest_nfg_census on)
  if (n1_frame_.plan_valid) {
    f.extra_813 = s.plan_facts.extra_813;
    f.t4_shared_scope = s.plan_facts.t4_shared_scope;
    f.t4_uncovered = s.plan_facts.t4_uncovered;  // (T4's coverage)
  }
  if (s.f2_pending) {
    s.f2_pending = false;
    f.t1_exp = s.f2_t1 == quest_n1::kRsT1Exp;
    f.t1_shape = s.f2_t1 == quest_n1::kRsT1Shape;
    ++s.c.f2_src;
    if (s.f2_lazy823) {
      ++s.c.lazy823_frames;
      s.c.lazy823 += s.f2_lazy823;
    }
  }
  ++s.c.dry_frames;
  ++s.c.dry_tail[quest_n1::N1DecideTail(f, true)];
  ++s.c.dry_f2[quest_n1::N1DecideF2(f, true)];
}

// ==== TAIL (bit 2) ========================================================
// RecordNativeFrame, after the A11 debt is paid and before the record loop (bits 2 or 8): the frame's TAIL facts. With
// bit 2 the plan decides (n1_frame_.tail = planned, tail_comp = T4); the census reads the same facts at the present.
void Gta4NativeGraphicsSystem::N1TailPlan(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint32_t width,
                                          uint32_t height,
                                          const std::shared_ptr<const NativeTextureResource>& present_source,
                                          bool hdr_output, bool diag) {
  N1State& s = *n1_;
  quest_n1::N1Facts f;
  f.bits = s.bits;
  f.xr_active = n1_frame_.xr;
  f.ceiling = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0;  // (a clean ceiling keeps TAIL)
  f.tripped = s.tripped != 0;
  f.hdr_output = hdr_output;
  // the AA modes RecordPresent would build (0x10 FXAA / spatial edge, SSAA, SMAA): TAIL has no T7 to run them
  const bool aa = (temporal_resolved_ ? 0u : GetNativePresentationAABits()) != 0u || IsNativeSmaaEnabled() ||
                  IsNativeSsaaEnabled();
  f.output_mode = aa ? 0x5Cu : 0x4Cu;
  f.temporal = temporal_display_ready_ || temporal_active_ || temporal_frame_prepared_ ||
               temporal_generated_frame_.has_generated_frame;
  f.diag = diag;
#if REX_PLATFORM_ANDROID
  const uint32_t ring = quest_xr::N1RingCheck(width, height);
  f.extent_mismatch = ring == 1u;
  f.g3 = ring == 2u;
  uint64_t serial = 0;
  const uint32_t win = quest_stereo::NdEyeWindowFrame(command_buffer, &serial);
  f.whole_eye = !(win & 1u);
  f.window_changed = (win & 8u) != 0;
  // (F2-E; the arm refuses F2-E while dirty, unproven frames counted)
  const bool win_gap = quest_n1::N1F2WinGap(s.f2e_win_serial, serial);
  s.f2e_win_serial = serial;
  s.f2e_win = quest_n1::N1F2WinFrame(s.f2e_win, f.whole_eye, f.window_changed || win_gap);
  if (s.f2e_win.unproven) ++s.c.f2e_unproven;
#else
  (void)command_buffer;
  (void)width;
  (void)height;
  f.extent_mismatch = true;  // (no XR ring off Android)
#endif
  f.have_eye = n1_frame_.eye != VK_NULL_HANDLE && n1_frame_.view != VK_NULL_HANDLE;
  f.periphery_valid = n1_frame_.periphery_valid;
  const size_t n = current_frame_.size();
  const size_t comp = NdFinalCompositeIndex();
  f.composite = comp != SIZE_MAX && comp < n && Cmd(comp).pipeline_state;
  uint32_t h813 = 0;
  if (f.composite) {
    const NativeCommand& t4 = Cmd(comp);
    h813 = t4.pipeline_state->render_targets[0].handle;
    f.composite = h813 != 0;
    const auto& ff = t4.fixed_function_state;
    f.t4_shared_scope =
        !quest_n1::N1T4Overwrites(ff.blend_enable, NativeColorWriteMaskForTarget(ff.color_write_mask, 0));
    // T4 covers 813: viewport / scissor contain the whole target, no depth / stencil / alpha test
    {
      quest_n1::N1T4CoverIn cv;
      cv.vp_x = std::bit_cast<float>(ff.viewport_bits[0]);
      cv.vp_y = std::bit_cast<float>(ff.viewport_bits[1]);
      cv.vp_w = std::bit_cast<float>(ff.viewport_bits[2]);
      cv.vp_h = std::bit_cast<float>(ff.viewport_bits[3]);
      cv.sc_l = ff.scissor[0];
      cv.sc_t = ff.scissor[1];
      cv.sc_r = ff.scissor[2];
      cv.sc_b = ff.scissor[3];
      cv.width = t4.pipeline_state->render_targets[0].width;   // (813's logical extent: its descriptor's)
      cv.height = t4.pipeline_state->render_targets[0].height;
      cv.depth_bound = t4.pipeline_state->depth_stencil.handle != 0;
      cv.depth_enable = ff.depth_enable != 0;
      cv.depth_function = ff.depth_function;
      cv.stencil_enable = ff.stencil_enable != 0;
      cv.two_sided = ff.two_sided_stencil != 0;
      cv.stencil_function = ff.stencil_function;
      cv.ccw_stencil_function = ff.ccw_stencil_function;
      cv.alpha_test = ff.alpha_test_enable != 0;
      cv.alpha_function = ff.alpha_function;
      cv.alpha_to_mask = ff.alpha_to_mask_enable != 0;
      f.t4_uncovered = !quest_n1::N1T4Covers(cv);
    }
    // extra_813: (T4, last) reads 813 by a resolve or writes it through MRT 1..3 / depth; T4's own MRT 1..3 too.
    // presenter: a draw in (T4, last) with no bound target (uses_presenter: it writes 885, which TAIL does not show)
    // - the plan's uses_presenter refusal instead of the after-the-fact presenter= defect
    const auto mrt813 = [&](const NativeCommand& c) {
      if (!c.pipeline_state) return false;
      for (uint32_t k = 1; k < kRenderTargetCount; ++k)
        if (c.pipeline_state->render_targets[k].handle == h813) return true;
      return c.pipeline_state->depth_stencil.handle == h813;
    };
    const quest_n1::N1TailScanOut scan = quest_n1::N1TailScan(n, comp, [&](size_t i) {
      quest_n1::N1TailCmd tc;
      const NativeCommand& c = View(i);
      if (c.type == CommandType::kResolve && c.bytes.size() >= sizeof(ResolveCommand)) {
        ResolveCommand r;
        std::memcpy(&r, c.bytes.data(), sizeof(r));
        tc.resolve_813 = r.source.handle == h813;
      } else if (c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
                 c.type == CommandType::kDrawIndexedPrimitive || c.type == CommandType::kClear) {
        tc.mrt_813 = mrt813(c);
        if (c.type != CommandType::kClear && c.pipeline_state) {
          const auto& ps = *c.pipeline_state;
          bool bound = ps.depth_stencil.handle != 0;
          for (const SurfaceDescriptor& rt : ps.render_targets) bound |= rt.handle != 0;
          tc.presenter = !bound;
        }
      }
      return tc;
    });
    f.extra_813 = mrt813(t4) || scan.extra != 0;
    f.uses_presenter = scan.presenter != 0;
  }
  // a11_predict: the A11 site's static gates on the frame's last command (the frontbuffer resolve of 813)
  {
    quest_n1::N1A11In a;
    const NativeCommand* last = n ? &Cmd(n - 1) : nullptr;
    if (last && last->type == CommandType::kResolve && last->bytes.size() >= sizeof(ResolveCommand)) {
      ResolveCommand r;
      std::memcpy(&r, last->bytes.data(), sizeof(r));
      const uint32_t flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
      a.last_resolve = h813 != 0 && r.source.handle == h813;
      a.matches_present = present_source && last->resolve_destination &&
                          present_source->generation == last->resolve_destination->generation;
      a.swap = last->resolve_swap != UINT32_MAX;
      a.depth = (flags & 7u) == 4u;
      a.clears = (flags & 0x300u) != 0;
      a.exponent = NativeResolveExponent(flags) != 0;
      a.params = r.parameters_valid != 0;
      a.sub = r.destination_level != 0 || r.destination_slice_or_face != 0;
      a.partial = (r.source_rectangle_valid && (r.source_rectangle.left > 0 || r.source_rectangle.top > 0)) ||
                  (r.destination_point_valid && (r.destination_point.x || r.destination_point.y));
      {
        std::lock_guard lock(cpu_read_textures_mutex_);
        a.cpu_read = cpu_read_textures_.contains(r.destination_texture);
      }
      if (present_source) {
        const auto other_use = texture_input_frames_.find(present_source->generation);
        a.texture_input = other_use != texture_input_frames_.end() && other_use->second + 120 >= submitted_frame;
      }
    }
    a.hdr_output = hdr_output;
    a.present_from_surface = REXCVAR_GET(gta4_native_present_from_surface);
    a.diag = diag;
    a.temporal = temporal_display_ready_ || temporal_active_;
    a.smaa = IsNativeSmaaEnabled();
    a.ssaa = IsNativeSsaaEnabled();
    f.a11_predict = !quest_n1::N1A11Predict(a);
  }
  f.flash_guard = REXCVAR_GET(gta4_quest_present_flash_guard) == 2u || REXCVAR_GET(gta4_quest_present_stale_guard) != 0u;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  f.two_queue = vulkan_device && vulkan_device->has_native_offscreen_queue();
  s.plan_facts = f;
  n1_frame_.plan_valid = true;
  if (!(s.bits & quest_n1::kN1Tail)) return;
  ++s.c.tail_frames;
  // O-S0 under TAIL: every n-th TAIL plan runs the legacy tail and its S0 present is the sample (N1PlanPresent).
  // (WX0 x O-S0) a due sample waits for a comparable frame (quest_n1::N1SampleTake: whole-eye, or this image's 885
  // periphery not stale at the frame start - n1_frame_.out_stale from N1SetOut, before the recording); without WX0
  // every frame is comparable and the cadence is today's
  if (s.bits & quest_n1::kN1Oracle)
    f.oracle_frame = quest_n1::N1SampleTake(s.os0_gate, (++s.tail_frame_counter % s.n) == 0,
                                            quest_n1::N1Os0Comparable(f.whole_eye, n1_frame_.out_stale),
                                            &s.c.wx_os0_held, &s.c.wx_os0_merged);
  const quest_n1::NdN1Reason why = quest_n1::N1DecideTail(f, false);
  if (why != quest_n1::kRsOk) {
    ++s.c.tail_refuse[why];
#if REX_PLATFORM_ANDROID
    if (why == quest_n1::kRsPeripheryInit) [[unlikely]]  // (Q3S PHASE A: as N1PlanPresent)
      quest_stereo::Q3sWholeAsk(quest_stereo::kQ3sAskPeriphery);
#endif
    n1_frame_.force_sample = why == quest_n1::kRsOracleFrame;
    if (s.bits & quest_n1::kN1F2) [[unlikely]] N1F2Plan(f, submitted_frame, false);  // (F2's refusal counted)
    return;
  }
  n1_frame_.tail = quest_n1::kTsPlanned;
  n1_frame_.tail_comp = comp;
  // F2: the walk plan's facts of this frame and its decision (planned: T1 deferred, decided at T4's arm)
  if (s.bits & quest_n1::kN1F2) [[unlikely]] N1F2Plan(f, submitted_frame, s.cxMode!=4 && comp == s.f2w.t4_index);
}

// The record loop's top for T4 (command_index == n1_frame_.tail_comp, after the merged-batch skip): the record-time
// checks, then E's shell for this frame. Nothing is recorded here (E's acquire barrier is emitted by N1TailAttach when
// T4's scope is prepared, outside any scope). pending_colors: the colour surfaces of the open deferred clear scope
// when it has a load-op clear (else nullptr): one of them 813 = arm[pending_clear].
void Gta4NativeGraphicsSystem::N1TailArm(VkCommandBuffer command_buffer, size_t command_index, bool merged,
                                         uint32_t width, uint32_t height,
                                         const std::array<NativeSurfaceImage*, kRenderTargetCount>* pending_colors) {
  (void)command_buffer;
  N1State& s = *n1_;
  n1_frame_.tail_comp = SIZE_MAX;  // (one arm per frame)
  if (n1_frame_.tail != quest_n1::kTsPlanned || command_index >= current_frame_.size()) return;
  const NativeCommand& t4 = Cmd(command_index);
  NativeSurfaceImage* src =
      t4.pipeline_state ? GetOrCreateSurfaceImage(t4.pipeline_state->render_targets[0], false,
                                                  VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false)
                        : nullptr;
  quest_n1::N1ArmIn in;
  in.merged = merged;
  in.view_ok = n1_frame_.eye != VK_NULL_HANDLE && n1_frame_.view != VK_NULL_HANDLE;
  in.src_ok = src && !src->is_reflection && src->aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
              src->samples == VK_SAMPLE_COUNT_1_BIT && src->format == VK_FORMAT_R16G16B16A16_SFLOAT &&
              src->resource.image && src->resource.view && src->layout != VK_IMAGE_LAYOUT_UNDEFINED;
  in.extent_ok = src && src->width == width && src->height == height;
  if (pending_colors && src)
    for (NativeSurfaceImage* p : *pending_colors) in.pending_clear_813 |= p == src;
  const quest_n1::N1ArmRefuse why = quest_n1::N1TailArmCheck(in);
  if (why != quest_n1::kArOk) {
    ++s.c.late_refuse[why];
    n1_frame_.tail = quest_n1::kTsOff;
    return;
  }
  NativeSurfaceImage& sh = s.shell;
  if (s.shell_image != n1_frame_.eye) {  // a new E (another mailbox image / recreated): a fresh identity
    sh = NativeSurfaceImage{};
    sh.lifetime_id = next_surface_lifetime_id_++;
    s.shell_image = n1_frame_.eye;
  }
  sh.descriptor = src->descriptor;
  sh.resource.image = n1_frame_.eye;
  sh.resource.view = n1_frame_.view;
  sh.format = ui::vulkan::VulkanPresenter::kEyeCompanionFormat;
  sh.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  sh.samples = VK_SAMPLE_COUNT_1_BIT;
  sh.width = src->width;
  sh.height = src->height;
  sh.logical_width = src->logical_width;
  sh.logical_height = src->logical_height;
  sh.is_reflection = false;
  sh.ever_written = true;
  sh.aspect_content = src->aspect_content;
  sh.materialized_serial = src->materialized_serial;
  // E rests in the guest output's internal layout between frames (periphery_valid implies layout_valid)
  sh.layout = n1_frame_.layout_valid ? ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout
                                     : VK_IMAGE_LAYOUT_UNDEFINED;
  n1_frame_.src813 = src;
  n1_frame_.t4_index = command_index;
  n1_frame_.tail = quest_n1::kTsArmed;
}

// After QuestResolveRenderingTarget (never inside it: the target memo returns targets without calling
// ResolveRenderingTarget and must never store a redirected one): a target whose colour 0 is 813 renders into E. The
// surface stays 813 for every bookkeeping path (placement, claims, materialization, layout of 813); the view and the
// format are E's (the pipeline key splits by format: RGBA8 variants of T4 / HUD pipelines).
// The first call after the arm is T4's own target (the arm sits right before T4's QuestResolveRenderingTarget): when
// T4's target does not resolve, or its colour 0 is not the 813 the arm checked, the frame is disarmed there - nothing
// has been drawn into E yet, the legacy tail runs (arm[t4_target]). Never a HUD draw into E without T4 before it.
void Gta4NativeGraphicsSystem::N1TailRedirect(NativeRenderingTarget& target, bool resolved) {
  // (the decision is quest_n1::N1RedirectDecide, host-tested with a memo stub)
  const quest_n1::N1RedirectAct act = quest_n1::N1RedirectDecide(
      n1_frame_.tail == quest_n1::kTsArmed, n1_frame_.tail_redirects, resolved,
      (target.color_attachment_mask & 1u) && target.color_surfaces[0] == n1_frame_.src813);
  if (act == quest_n1::kRdDisarm) {
    ++n1_->c.late_refuse[quest_n1::kArT4Target];
    n1_frame_.tail = quest_n1::kTsOff;
    n1_frame_.src813 = nullptr;
    // F2 went live at the arm: lost - T4's legacy fields back; the loop records the deferred T1 now
    if (n1_frame_.f2 == quest_n1::kF2Live) [[unlikely]] n1_frame_.f2_need_t1 = N1F2OnDisarm();
    return;
  }
  if (act != quest_n1::kRdRedirect) return;
  ++n1_frame_.tail_redirects;
  target.color_views[0] = n1_frame_.view;
  target.color_formats[0] = ui::vulkan::VulkanPresenter::kEyeCompanionFormat;
  // F2 live: T4's redirected target, for O-F2's replays
  if (n1_frame_.tail_redirects == 1 && n1_frame_.f2 == quest_n1::kF2Live) [[unlikely]] {
    n1_->f2_target = target;
    n1_->f2_target_ok = true;
  }
}

// After TransitionRenderingTarget (outside any scope; the scope is begun or deferred after it): E into
// COLOR_ATTACHMENT for a redirected target. The first one (T4) acquires E from the guest output's internal layout:
// srcStage includes kGuestOutputInternalStageMask (chains with the XR copy's after-barrier, as S0's acquire).
void Gta4NativeGraphicsSystem::N1TailAttach(VkCommandBuffer command_buffer, const NativeRenderingTarget& target) {
  if (n1_frame_.tail != quest_n1::kTsArmed) return;
  if (!(target.color_attachment_mask & 1u) || target.color_views[0] != n1_frame_.view) return;
  // F2 live, T4's target (the first redirected attach): T4 samples 813 - SHADER_READ_ONLY after the target
  // transition moved it to COLOR_ATTACHMENT (its attachment is E's view)
  if (n1_frame_.f2 == quest_n1::kF2Live && !n1_frame_.f2_813_read) [[unlikely]] N1F2Read813(command_buffer);
  NativeSurfaceImage& sh = n1_->shell;
  if (sh.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) return;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(sh.layout, VK_IMAGE_ASPECT_COLOR_BIT);
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = sync.access | (sh.layout == ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout
                                       ? ui::vulkan::VulkanPresenter::kGuestOutputInternalAccessMask
                                       : 0u);
  b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  b.oldLayout = sh.layout;
  b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = sh.resource.image;
  b.subresourceRange = ui::vulkan::util::InitializeSubresourceRange();
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdPipelineBarrier(
      command_buffer, sync.stages | ui::vulkan::VulkanPresenter::kGuestOutputInternalStageMask,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
  sh.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}

// TaaAtCommand: TAA LITE's target is the shell while armed (it reads E as eyeColor, blits the apply image into E and
// restores the shell's layout; RGBA8 -> RGBA8 NEAREST is a same-format copy).
Gta4NativeGraphicsSystem::NativeSurfaceImage* Gta4NativeGraphicsSystem::N1TailTaaTarget(NativeSurfaceImage* x) {
  if (n1_frame_.tail != quest_n1::kTsArmed || !x || x != n1_frame_.src813) return x;
  return &n1_->shell;
}

// The shell's content stamps follow 813's (the HUD's claims land on 813: its writer serial is this frame's last write),
// so the present judges and the resolve's content source see this frame's picture.
namespace {
template <typename Surface>
void N1ShellSync(Surface& shell, const Surface& src) {
  shell.aspect_content = src.aspect_content;
  shell.materialized_serial = src.materialized_serial;
  shell.last_used_frame = src.last_used_frame;
  shell.last_used_submission = src.last_used_submission;
}
}  // namespace

// The A11 site took the frame's frontbuffer resolve (surface = 813): while armed the deferred resolve's source is E -
// recorded as the debt the next frame pays from E - and the present shows the shell. Returns the surface the present
// site shows (the shell, or `surface` when TAIL is not armed).
Gta4NativeGraphicsSystem::NativeSurfaceImage* Gta4NativeGraphicsSystem::N1TailA11(NativeSurfaceImage* surface) {
  if (n1_frame_.tail != quest_n1::kTsArmed) return surface;
  N1State& s = *n1_;
  if (surface != n1_frame_.src813) {  // (not 813: no debt from E; the frame still shows E - its draws went there)
    ++s.c.a11_other;
    n1_frame_.tail = quest_n1::kTsA11;
    return surface;
  }
  N1ShellSync(s.shell, *surface);
  ++s.c.a11;
  s.debt.valid = true;
  s.debt.epoch = ui::vulkan::VulkanPresenter::EyeCompanionEpoch();
  s.debt.image = NativeVulkanHandleIdentity(n1_frame_.eye);
  s.debt.width = s.shell.width;
  s.debt.height = s.shell.height;
  s.debt_eye = n1_frame_.eye;
  s.debt_view = n1_frame_.view;
  s.debt_content = s.shell.aspect_content;
  s.debt_materialized_serial = s.shell.materialized_serial;
  n1_frame_.tail = quest_n1::kTsA11;
  return &s.shell;
}

// The record loop's final frontbuffer resolve while armed and A11 did not take it (the late path): RecordResolve reads
// the shell (E) instead of 813 - never as a resolve swap (RecordResolve skips the swap path while n1_resolve_src_ is
// set) - and T7 is still not recorded. Returns true when the override is set (N1TailLateEnd clears it).
bool Gta4NativeGraphicsSystem::N1TailLateBegin(size_t command_index, bool matches_present) {
  if (n1_frame_.tail != quest_n1::kTsArmed || !matches_present || command_index + 1 != current_frame_.size())
    return false;
  N1State& s = *n1_;
  if (n1_frame_.src813) N1ShellSync(s.shell, *n1_frame_.src813);
  n1_resolve_src_ = &s.shell;
  n1_frame_.tail = quest_n1::kTsLate;
  ++s.c.late;
  return true;
}
void Gta4NativeGraphicsSystem::N1TailLateEnd(bool recorded) {
  n1_resolve_src_ = nullptr;
  if (!recorded) ++n1_->c.late_failed;
}

// RecordNativeFrame's start, the A11 debt paid (the frame does not resolve the generation again): after a TAIL frame
// its source is that frame's E through the debt shell, sampled in SHADER_READ_ONLY (RecordResolve's content source;
// its conversion's source barrier is SHADER_READ_ONLY -> SHADER_READ_ONLY, no transition: the presenter may be copying
// that E). Returns quest_n1::N1DebtAct (kDaLost: the caller records nothing - the frontbuffer keeps its older picture).
uint8_t Gta4NativeGraphicsSystem::N1DebtBegin() {
  N1State& s = *n1_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  const bool two_queue = vulkan_device && vulkan_device->has_native_offscreen_queue();
  const quest_n1::N1DebtAct act =
      quest_n1::N1DebtDecide(true, s.debt, ui::vulkan::VulkanPresenter::EyeCompanionEpoch(), two_queue);
  s.debt.valid = false;  // (consumed)
  if (act == quest_n1::kDaLost) {
    ++s.c.debt_lost;
    NfgLog(fmt::format("n1 debt lost: E {:x} (epoch {} -> {}, two_queue {})", s.debt.image, s.debt.epoch,
                       ui::vulkan::VulkanPresenter::EyeCompanionEpoch(), two_queue));
    return act;
  }
  if (act != quest_n1::kDaFromE) return act;
  NativeSurfaceImage& d = s.debt_shell;
  if (s.debt_shell_image != s.debt_eye) {
    d = NativeSurfaceImage{};
    d.lifetime_id = next_surface_lifetime_id_++;
    s.debt_shell_image = s.debt_eye;
  }
  d.descriptor = s.shell.descriptor;
  d.resource.image = s.debt_eye;
  d.resource.view = s.debt_view;
  d.format = ui::vulkan::VulkanPresenter::kEyeCompanionFormat;
  d.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  d.samples = VK_SAMPLE_COUNT_1_BIT;
  d.width = s.debt.width;
  d.height = s.debt.height;
  d.logical_width = s.shell.logical_width;
  d.logical_height = s.shell.logical_height;
  d.is_reflection = false;
  d.ever_written = true;
  d.aspect_content = s.debt_content;
  d.materialized_serial = s.debt_materialized_serial;
  d.layout = ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout;  // (released there by its frame; never moved)
  n1_resolve_src_ = &d;
  return act;
}
// The debt's RecordResolve from E returned `recorded`: debt_e counts the payments that were recorded, debt_failed
// the ones RecordResolve refused (the frontbuffer texture keeps an older picture: a validator defect).
void Gta4NativeGraphicsSystem::N1DebtPaid(bool recorded) {
  N1State& s = *n1_;
  if (recorded) {
    ++s.c.debt_e;
    return;
  }
  if (s.c.debt_failed++ < 8)
    NfgLog(fmt::format("n1 debt failed: RecordResolve from E {:x} refused ({}x{}); the frontbuffer keeps an older "
                       "picture",
                       s.debt.image, s.debt.width, s.debt.height));
}
void Gta4NativeGraphicsSystem::N1DebtEnd() {
  n1_resolve_src_ = nullptr;
  // a debt still valid here was not paid: the frame resolved the generation again (it drops with A11's command)
  if (n1_->debt.valid) ++n1_->c.debt_again;
  n1_->debt.valid = false;
}

// The present site of a frame that shows E (armed or later): T7 is not recorded; judge_refused = a present judge
// refused the publication (flash / stale guard: the frame is not published, as today); skipped = T4's draw was never
// recorded after its target was redirected (the present site refused the publication: the previous one stays on
// screen instead of a stale window under a fresh HUD; arm[t4_skipped], E damaged).
// presenter_draws: a legacy uses_presenter draw wrote 885 this frame (the plan refuses those in (T4, last); one
// elsewhere in the frame is still counted presenter=, a defect: that draw is not in E).
void Gta4NativeGraphicsSystem::N1TailPresented(bool judge_refused, bool skipped, bool presenter_draws) {
  N1State& s = *n1_;
  if (n1_frame_.tail == quest_n1::kTsArmed) ++s.c.tail_missing;  // (armed, no final resolve reached: E shown anyway)
  if (presenter_draws) ++s.c.tail_presenter;
  if (skipped) ++s.c.late_refuse[quest_n1::kArT4Skipped];
  n1_frame_.tail_presented = true;
  n1_frame_.tail_published = !judge_refused && !skipped;
  // a late-path frame is a texture-path present right after an A11 publication: the flash judge's structural
  // suspect (guard 1 refuses it) - counted flash_late= and judged with late=, not with flash_refused=
  if (judge_refused) ++(n1_frame_.tail == quest_n1::kTsLate ? s.c.flash_late : s.c.flash_refused);
  if (n1_frame_.tail_published) ++s.c.take_tail;
  // warm_built at the source: a synchronous build of a pipeline drawing into E on this frame
  if (n1_frame_.tail_built) ++s.c.warm_built;
  n1_frame_.taken = true;
  n1_frame_.e_written = true;
}

// RecordResolve / PrepareSurfaceContent after T4's draw on an armed frame: a read of 813 through a placement alias (a
// resolve of another handle whose placement owner is 813, a materialization out of 813) or a materialization into 813.
// Under TAIL 813 holds the pre-T4 scene where today it holds the composite + HUD (a read), or the write lands in 813
// instead of E (a materialization into 813): x813=, a validator defect. Callers test n1_frame_.t4_drawn first (one byte
// test while off).
void Gta4NativeGraphicsSystem::N1NoteX813(const char* what) {
  if (!n1_ || !quest_n1::N1TailShowsE(n1_frame_.tail)) return;
  if (n1_->c.x813++ < 8) NfgLog(fmt::format("n1 x813: {} after T4 on a TAIL frame (813 is not the picture)", what));
}

// NfgPlanFrame (gta4_quest_nfg_census with n1 bit 8; the classifier's plan of this frame): F2's census sources - T1's
// exponent / shape and the order-aware lazy-823 readers (draws after T1 sampling 823 other than T4). Consumed by the
// census of the same frame (s.f2_pending).
void Gta4NativeGraphicsSystem::N1F2CensusPlan(const std::vector<NativeCommand*>& commands) {
  N1State& s = *n1_;
  const quest_nfg::NfgFramePlan& p = nfg_->plan;
  const size_t n = std::min(commands.size(), p.phase.size());
  size_t comp = SIZE_MAX;
  for (size_t i = n; i-- > 0;) {
    if (View(commands, i) && NdIsFinalCompositeDraw(*View(commands, i))) {
      comp = View(commands, i)->temporal_composite_mode ? SIZE_MAX : i;
      break;
    }
  }
  quest_n1::N1T1In t1;
  const size_t ti = p.t1;
  if (ti < n && Cmd(commands, ti) && Cmd(commands, ti)->type == CommandType::kResolve &&
      Cmd(commands, ti)->bytes.size() >= sizeof(ResolveCommand) && Cmd(commands, ti)->resolve_destination) {
    const NativeCommand& c = *Cmd(commands, ti);
    ResolveCommand r;
    std::memcpy(&r, c.bytes.data(), sizeof(r));
    const uint32_t flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
    const auto& info = c.resolve_destination->info;
    t1.found = true;
    t1.exponent = NativeResolveExponent(flags);
    t1.full_rect = !r.source_rectangle_valid ||
                   (r.source_rectangle.left <= 0 && r.source_rectangle.top <= 0 &&
                    r.source_rectangle.right >= int32_t(info.width + 1) &&
                    r.source_rectangle.bottom >= int32_t(info.height + 1));
    t1.point0 = !r.destination_point_valid || (!r.destination_point.x && !r.destination_point.y);
    t1.level0 = !r.destination_level && !r.destination_slice_or_face;
    // the sanitize F2 stands for (kResolveConversionFlagXenosFloat16Pack) keys on the HOST destination format
    // (RecordResolveConversion: destination.format == R16G16B16A16_SFLOAT); the guest format only when the host image
    // does not exist yet (its first resolve)
    {
      const auto host = native_texture_images_.find(c.resolve_destination->generation);
      t1.f16_dest = host != native_texture_images_.end() && host->second
                        ? host->second->format == VK_FORMAT_R16G16B16A16_SFLOAT
                        : info.format == xenos::TextureFormat::k_16_16_16_16_FLOAT;
    }
    t1.same_extent = info.width + 1 == r.source.width && info.height + 1 == r.source.height;
    t1.swap = c.resolve_swap != UINT32_MAX;
  }
  s.f2_t1 = quest_n1::N1T1Reason(t1);
  uint32_t lazy = 0;
  if (t1.found && nd_lite_view_) {
    const quest_nfg::NfgLiteAccess access{nd_lite_view_, uint32_t(CommandType::kPresent)};
    const uint64_t g823b = p.g823b, g823 = p.roles.g823;
    lazy = quest_n1::N1Lazy823After(std::min<size_t>(n, access.size()), ti, comp, [&](size_t i) {
      const quest_nfg::NfgCmd c = access.at(i);
      return c.gm.IsDraw() && ((g823b && c.gm.SampleMask(g823b)) || (g823 && c.gm.SampleMask(g823)));
    });
  }
  s.f2_lazy823 = lazy;
  s.f2_pending = true;
}

bool Gta4NativeGraphicsSystem::N1NeedsTimestamps() const { return (n1_bits_ & quest_n1::kN1Gpu) != 0; }

// NfgOnSlotCompleted: the frame's GPU time (N0's bracket) and N0's trip verdict.
void Gta4NativeGraphicsSystem::N1OnFrameGpu(double ms, bool trip) {
  N1State& s = *n1_;
  ++s.c.gpu_n;
  s.c.gpu_sum += ms;
  s.gpu_max = std::max(s.gpu_max, ms);
  if (!trip || !(s.bits & quest_n1::kN1Gpu)) return;
  ++s.c.trips;
  s.tripped = s.cvar;
  NfgLog(fmt::format("n1 trip: frame GPU {:.2f} ms (median {:.2f} ms, floor {:.0f} ms, abs {:.0f} ms) -> bits {:#x} "
                     "({}) dropped until gta4_quest_n1 changes",
                     ms, nfg_->trip.last_median, nfg_->trip.floor_ms, nfg_->trip.abs_ms, s.bits,
                     quest_n1::N1BitsText(s.bits)));
  s.bits &= ~quest_n1::kN1Gpu;
  n1_bits_ = s.bits;
}

// RecordNativeFrame pays A11's deferred frontbuffer resolve of the previous frame now (the frame does not resolve it
// again). A separate
// input: the classifier's frontbuffer_debt reason keeps its meaning. Counted on the census line (debt_paid=) and on the
// N1 line (debt=).
void Gta4NativeGraphicsSystem::NfgNoteDebtPaid() {
  if (nfg_ && nfg_->census) ++nfg_->census_w.debt_paid;
  if (n1_) [[unlikely]] ++n1_->c.debt;
}

void Gta4NativeGraphicsSystem::N1WindowReset() {
  N1State& s = *n1_;
#if REX_PLATFORM_ANDROID
  // the stereo layer's N1-hinted scope tally (cumulative)
  quest_stereo::NdN1PostCounts(&s.c.f2e_fov.n1_scopes, &s.c.f2e_fov.n1_keep);
#endif
  s.c.wx_ui_read = ui::vulkan::VulkanPresenter::Wx0UiReads();
  s.c.wx_ui_stale = ui::vulkan::VulkanPresenter::Wx0UiReadStale();
  s.w0 = s.c;
  s.c.f2e_fov.e_imax = s.c.f2e_fov.e_bmax = 0;  // (E-vs-B window maxima)
  s.gpu_max = 0.0;
  s.f2_imax = s.f2_bmax = 0;  // (O-F2's window maxima)
  s.f2lite_max_ns = 0;        // (GPU4 F2)
#if REX_PLATFORM_ANDROID
  quest_xr::N1OracleTotals(s.xr0, quest_n1::kXwCount);
#endif
}

// NfgFrameEnd, every ~5 s: the GTA4NFG n1 line while a bit is set (once more after it goes to 0).
void Gta4NativeGraphicsSystem::N1Log(double seconds) {
  N1State& s = *n1_;
  if (!s.bits && !s.last_logged && !s.tripped) {
    N1WindowReset();
    return;
  }
#if REX_PLATFORM_ANDROID
  // the stereo layer's N1-hinted scope tally (cumulative)
  quest_stereo::NdN1PostCounts(&s.c.f2e_fov.n1_scopes, &s.c.f2e_fov.n1_keep);
#endif
  s.c.wx_ui_read = ui::vulkan::VulkanPresenter::Wx0UiReads();
  s.c.wx_ui_stale = ui::vulkan::VulkanPresenter::Wx0UiReadStale();
  const N1State::Counters& c = s.c;
  const N1State::Counters& w = s.w0;
  uint64_t xr[quest_n1::kXwCount] = {};
#if REX_PLATFORM_ANDROID
  quest_xr::N1OracleTotals(xr, quest_n1::kXwCount);
#endif
  const auto xd = [&](uint32_t i) { return xr[i] - s.xr0[i]; };
  const auto reasons = [](const std::array<uint64_t, quest_n1::kRsCount>& now,
                          const std::array<uint64_t, quest_n1::kRsCount>& was) {
    std::string out;
    for (uint32_t r = 0; r < quest_n1::kRsCount; ++r)
      if (now[r] != was[r]) out += fmt::format("{}{}:{}", out.empty() ? "" : ",", quest_n1::N1ReasonName(r), now[r] - was[r]);
    return out.empty() ? std::string("-") : out;
  };
  std::string refused;
  for (uint32_t r = 0; r < quest_n1::kLrCount; ++r)
    if (s.refused[r])
      refused += fmt::format("{}{}:{}", refused.empty() ? "" : ",", quest_n1::kN1LatchRefuseNames[r],
                             quest_n1::N1BitsText(s.refused[r]));
  quest_n1::N1OracleTally win;
  for (uint32_t v = 0; v < quest_n1::kVdCount; ++v) win.v[v] = xd(quest_n1::kXwVerdict + v);
  const uint64_t os_n = xd(quest_n1::kXwN), os_d1 = xd(quest_n1::kXwD1), os_up = xd(quest_n1::kXwUp);
  std::string controls;
  for (uint32_t k = 1; k < quest_n1::kCtlCount; ++k) {
    const uint32_t b = quest_n1::kXwCtl + 3u * (k - 1u);
    controls += fmt::format("{}c{}:{}/{}/{}", k > 1 ? "," : "", k, xd(b), xd(b + 1), xd(b + 2));
  }
  // up=- without one-code diffs (an exact S0t window), not 0.00; rules = a level, printed raw
  const std::string up_text = os_d1 ? fmt::format("{:.2f}", double(os_up) / double(os_d1)) : std::string("-");
  const std::string rules_text =
      xr[quest_n1::kXwRules] ? fmt::format("{}", xr[quest_n1::kXwRules] - 1u) : std::string("-");
  const uint64_t gpu_n = c.gpu_n - w.gpu_n;
  // TAIL: the arm's record-time refusals by kind, their sum (late_refuse=)
  std::string arm;
  uint64_t arm_sum = 0;
  for (uint32_t k = 1; k < quest_n1::kArCount; ++k) {
    const uint64_t d = c.late_refuse[k] - w.late_refuse[k];
    arm_sum += d;
    if (d) arm += fmt::format("{}{}:{}", arm.empty() ? "" : ",", quest_n1::kN1ArmRefuseNames[k], d);
  }
  const std::string tail_block = fmt::format(
      "tail[frames={} trefuse[{}] arm[{}] late_failed={} missing={} a11_other={} debt_e={} warm_built={} "
      "presenter={} a11={} debt_failed={} debt_again={} flash_late={} x813={}]",
      c.tail_frames - w.tail_frames, reasons(c.tail_refuse, w.tail_refuse), arm.empty() ? "-" : arm,
      c.late_failed - w.late_failed, c.tail_missing - w.tail_missing, c.a11_other - w.a11_other,
      c.debt_e - w.debt_e, c.warm_built - w.warm_built, c.tail_presenter - w.tail_presenter, c.a11 - w.a11,
      c.debt_failed - w.debt_failed, c.debt_again - w.debt_again, c.flash_late - w.flash_late, c.x813 - w.x813);
  // F2 (quest/n1/n1_f2.inc): its plan refusals, the walk's verdicts, the lazy T1, the defects, O-F2
  quest_n1::N1OracleTally f2win;
  for (uint32_t v = 0; v < quest_n1::kVdCount; ++v) f2win.v[v] = c.f2_v[v] - w.f2_v[v];
  std::string f2ctl_text;
  for (uint32_t k = 1; k < quest_n1::kF2CtlCount; ++k)
    // (c4 = F2-E's band-T1 control, printed only when it ran in the window: without F2-E the text is today's; c5 =
    // F2-E's rate control under T4 foveation, likewise)
    if (k < quest_n1::kF2CtlBandT1 || c.f2_ctl[k][0] + c.f2_ctl[k][1] + c.f2_ctl[k][2] !=
                                          w.f2_ctl[k][0] + w.f2_ctl[k][1] + w.f2_ctl[k][2])
    f2ctl_text += fmt::format("{}c{}:{}/{}/{}", k > 1 ? "," : "", k, c.f2_ctl[k][0] - w.f2_ctl[k][0],
                              c.f2_ctl[k][1] - w.f2_ctl[k][1], c.f2_ctl[k][2] - w.f2_ctl[k][2]);
  const std::string f2_block = fmt::format(
      "f2[frames={} frefuse[{}] live={} t1_late={} deferred={} lost={} unreached={} pipe_failed={} t1_failed={} "
      "edge_open={} edge_untaped={} walk[{}] of2[{} n={} pass={} fail={} vacuous={} invalid={} imax={} bmax={} "
      "band_d1={} skips={}] f2ctl[{}] f2samples[oracle,c1,c2]={},{},{} s0={} no_after={} src_late={} prev823={} "
      "cpu823={} filter={} fam[stock,override]={},{} famref={},{} fam_late={} warm={} warm_failed={} "
      "lazy[r823,s823,w813h,w813a,c813]={},{},{},{},{}]",
      c.f2_frames - w.f2_frames, reasons(c.f2_refuse, w.f2_refuse), c.take_f2 - w.take_f2, c.t1_late - w.t1_late,
      c.t1_deferred - w.t1_deferred, c.f2_lost - w.f2_lost, c.f2_unreached - w.f2_unreached,
      c.f2_pipe_failed - w.f2_pipe_failed, c.t1_failed - w.t1_failed, c.f2_edge_open - w.f2_edge_open,
      c.f2_edge_untaped - w.f2_edge_untaped, reasons(c.f2_walk, w.f2_walk),
      quest_n1::kN1VerdictNames[f2win.Window()], f2win.v[0] + f2win.v[1] + f2win.v[2] + f2win.v[3],
      f2win.v[quest_n1::kVdPass], f2win.v[quest_n1::kVdFail], f2win.v[quest_n1::kVdVacuous],
      f2win.v[quest_n1::kVdInvalid], s.f2_imax, s.f2_bmax, c.f2_band_d1 - w.f2_band_d1, c.f2_skips - w.f2_skips,
      f2ctl_text, c.f2_samples[1] - w.f2_samples[1], c.f2_samples[2] - w.f2_samples[2],
      c.f2_samples[3] - w.f2_samples[3], c.f2_s0 - w.f2_s0, c.f2_no_after - w.f2_no_after,
      c.f2_src_late - w.f2_src_late, c.f2_prev823 - w.f2_prev823, c.f2_cpu823 - w.f2_cpu823,
      c.f2_filter - w.f2_filter, c.f2_fam[0] - w.f2_fam[0], c.f2_fam[1] - w.f2_fam[1],
      c.f2_fam_refused[0] - w.f2_fam_refused[0], c.f2_fam_refused[1] - w.f2_fam_refused[1],
      c.f2_fam_late - w.f2_fam_late, c.f2_warm - w.f2_warm, c.f2_warm_failed - w.f2_warm_failed,
      c.f2_lazy_part[0] - w.f2_lazy_part[0], c.f2_lazy_part[1] - w.f2_lazy_part[1],
      c.f2_lazy_part[2] - w.f2_lazy_part[2], c.f2_lazy_part[3] - w.f2_lazy_part[3],
      c.f2_lazy_part[4] - w.f2_lazy_part[4]);
  // (F2-K, after the f2[...] block so its parsers keep their shape) walk plans with the key rule, frames whose only
  // address-match writes were foreign keys, the arm guard's mismatches (serial, image, view, the walk's view) and the
  // frames it sent late
  // (printed only while the key rule ran in the window: with gta4_quest_n1_f2_key 0 the line is today's)
  // (+ the in-place O-F2 frames (T1 at its own place), those with a forgiven write, the latch)
  const std::string f2k_block =
      c.f2k_frames == w.f2k_frames && !s.f2k_latched
          ? std::string()
          : fmt::format(" f2k[frames={} w813k={} late={} guard[serial,image,view,walkview]={},{},{},{} inplace={} "
                        "ofor={} neg813={} latched={}]",
                        c.f2k_frames - w.f2k_frames, c.f2k_w813k - w.f2k_w813k, c.f2k_late - w.f2k_late,
                        c.f2k_guard[0] - w.f2k_guard[0], c.f2k_guard[1] - w.f2k_guard[1],
                        c.f2k_guard[2] - w.f2k_guard[2], c.f2k_guard[3] - w.f2k_guard[3],
                        c.f2k_inplace - w.f2k_inplace, c.f2k_inplace_foreign - w.f2k_inplace_foreign,
                        c.f2k_neg813 - w.f2k_neg813, s.f2k_latched ? 1 : 0);
  // (F2-E, after f2k[...]; printed only while gta4_quest_n1_f2_edge is set or edge frames ran in the window)
  std::string f2e_fb_text;
  for (uint32_t k = 1; k <= quest_n1::kEdFbPrinted; ++k)  // (the fov reasons: f2efov[...] below)
    f2e_fb_text += fmt::format("{}{}", k > 1 ? "," : "", c.f2e_fb[k] - w.f2e_fb[k]);
  std::string f2e_block =
      c.f2e_frames == w.f2e_frames && !(s.cxMode ? 1u : REXCVAR_GET(gta4_quest_n1_f2_edge))
          ? std::string()
          : fmt::format(" f2e[cvar={} frames={} exact={} inplace={} checked={} fb[no_window,too_many,miss,blend,target,"
                        "shape,vrs_post]={} passes={} t1rects={} lrects={} band[taken,full]={},{} unreached={} "
                        "broken={} c4={} c3_bandonly={} neg813_r={} inplace_band={} t1reuse={} c4[neg,full]={},{} "
                        "wdirty={}]",
                        (s.cxMode ? 1u : REXCVAR_GET(gta4_quest_n1_f2_edge)), c.f2e_frames - w.f2e_frames, c.f2e_exact - w.f2e_exact,
                        c.f2e_inplace - w.f2e_inplace, c.f2e_checked - w.f2e_checked, f2e_fb_text,
                        c.f2e_passes - w.f2e_passes, c.f2e_t1rects - w.f2e_t1rects, c.f2e_lrects - w.f2e_lrects,
                        c.f2e_band_taken - w.f2e_band_taken, c.f2e_band_full - w.f2e_band_full,
                        c.f2e_unreached - w.f2e_unreached, c.f2e_broken - w.f2e_broken,
                        c.f2_samples[5] - w.f2_samples[5], c.f2_c3_bandonly - w.f2_c3_bandonly,
                        c.f2k_neg813_r - w.f2k_neg813_r, c.f2e_inplace_band - w.f2e_inplace_band,
                        c.f2e_t1reuse - w.f2e_t1reuse, c.f2e_c4_neg - w.f2e_c4_neg, c.f2e_c4_full - w.f2e_c4_full,
                        c.f2e_wdirty - w.f2e_wdirty);
  // (F2-E under T4 foveation; only with the f2e block, after it so its parsers keep their shape) frames whose T4 scope
  // took a rate map: exact / fallbacks by reason (grid, rate, unknown; other = fb[...] or broken), the legacy rect area
  // of those frames unsnapped / snapped and their T1 rect area (texels, summed), the O-F2 samples' rate identity
  // (ok = A, A's band passes and B under E's map; bad = not judged; ctl / ctl_vacuous = c5) and the ok ones under a
  // coarse map, c5 samples; (f2e-fov-fix) vtaa: F2-E frames whose V ran before / after TAA's blit into E (after = 0)
  // and e_taa = E-vs-B eyes whose E copy TAA then wrote over on the same frame (the order exercised)
  if (!f2e_block.empty()) {
    const quest_n1::N1F2FovTally& fc = c.f2e_fov;
    const quest_n1::N1F2FovTally& fw = w.f2e_fov;
    f2e_block += fmt::format(
        " f2efov[frames={} exact={} fb[grid,rate,unknown]={},{},{} other={} px[band0,band,t1]={},{},{} "
        "rid[ok,bad,ctl,ctl_vacuous]={},{},{},{} rid_fov={} c5={} e[n,pass,fail,imax,bmax]={},{},{},{},{} "
        "keep[t4,n1_scopes,n1_keep]={},{},{} vtaa[before,after,e_taa]={},{},{}]",
        fc.frames - fw.frames, fc.exact - fw.exact, fc.fb[0] - fw.fb[0], fc.fb[1] - fw.fb[1], fc.fb[2] - fw.fb[2],
        fc.other - fw.other, fc.px_band0 - fw.px_band0, fc.px_band - fw.px_band, fc.px_t1 - fw.px_t1,
        fc.rid[quest_n1::kRidOk] - fw.rid[quest_n1::kRidOk], fc.rid[quest_n1::kRidBad] - fw.rid[quest_n1::kRidBad],
        fc.rid[quest_n1::kRidCtl] - fw.rid[quest_n1::kRidCtl],
        fc.rid[quest_n1::kRidCtlVacuous] - fw.rid[quest_n1::kRidCtlVacuous], fc.rid_fov - fw.rid_fov,
        c.f2_samples[6] - w.f2_samples[6], fc.e_n - fw.e_n, fc.e_pass - fw.e_pass, fc.e_fail - fw.e_fail, fc.e_imax,
        fc.e_bmax, fc.t4_keep - fw.t4_keep, fc.n1_scopes - fw.n1_scopes, fc.n1_keep - fw.n1_keep,
        fc.v_taa_before - fw.v_taa_before, fc.v_taa_after - fw.v_taa_after, fc.e_taa - fw.e_taa);
    // (its own block after f2efov[...] so the older parsers keep their shape) F2-E frames refused at the arm after an
    // eye-window move (ref), frames not proven equal to the path without F2-E (unproven: must be 0 for an exactness
    // claim), barriers between band T1 scopes (t1deps = band T1 rects - band T1 frames - t1clip when no frame lost
    // every rect), band T1 rects the clip left empty (t1clip)
    f2e_block += fmt::format(" f2ewin[ref={} unproven={} t1deps={} t1clip={}]", c.f2e_wref - w.f2e_wref,
                             c.f2e_unproven - w.f2e_unproven, c.f2e_t1deps - w.f2e_t1deps,
                             c.f2e_t1clip - w.f2e_t1clip);
    // (F2-E form A; its own block after f2ewin[...] so the older parsers keep their shape; not printed while
    // gta4_quest_n1_f2_band is 0 and no merged scope ran in the window - today's line) mode = the cvar now; merged band
    // T1 scopes / draws (pure bit-1 window: scopes = band[taken] unless a frame lost every rect, draws = t1rects -
    // t1clip, t1deps 0), merged band T4 scopes / draws (pure bit-2 window: scopes = passes, draws = lrects), the merged
    // scopes' render-area pixels (risk 1 of the design: the trace's surfaces of that size)
    if (REXCVAR_GET(gta4_quest_n1_f2_band) || c.f2eb_t1_scopes != w.f2eb_t1_scopes ||
        c.f2eb_t4_scopes != w.f2eb_t4_scopes) {
      f2e_block += fmt::format(" f2eband[mode={} t1[scopes,draws]={},{} t4[scopes,draws]={},{} area[t1,t4]={},{}",
                               REXCVAR_GET(gta4_quest_n1_f2_band), c.f2eb_t1_scopes - w.f2eb_t1_scopes,
                               c.f2eb_t1_draws - w.f2eb_t1_draws, c.f2eb_t4_scopes - w.f2eb_t4_scopes,
                               c.f2eb_t4_draws - w.f2eb_t4_draws, c.f2eb_t1_area - w.f2eb_t1_area,
                               c.f2eb_t4_area - w.f2eb_t4_area);
      // (O-F2 c6, --n1-neg only: printed when it ran in the window) the samples whose merged band T1 / band T4 scope
      // dropped its last draw; on such a sample the merged draws are one short of the rects
      if (c.f2eb_c6_t1 != w.f2eb_c6_t1 || c.f2eb_c6_t4 != w.f2eb_c6_t4)
        f2e_block += fmt::format(" c6[t1,t4]={},{}", c.f2eb_c6_t1 - w.f2eb_c6_t1, c.f2eb_c6_t4 - w.f2eb_c6_t4);
      f2e_block += "]";
    }
  }
  // (WX0, gta4_quest_n1_whole; at the line's end so the older parsers keep their shape; not printed while the cvar is 0
  // and nothing moved in the window - today's line) mode = the cvar / latched bits, every = gta4_quest_n1_whole_885_every
  std::string wx_block;
  if (s.whole_cvar || c.wx_whole != w.wx_whole || c.wx_stale_shown != w.wx_stale_shown ||
      c.wx_ui_stale != w.wx_ui_stale)
    wx_block = fmt::format(" wx0[mode={:#x}/{:#x} every={} age_max={} whole={} skip={} p885={} every_n={} win={} age={} "
                           "sample={} untaken={} stale_shown={} ui_read={} ui_read_stale={}]",
                           s.whole_cvar, s.whole, s.whole_every, s.whole_age_max, c.wx_whole - w.wx_whole,
                           c.wx_skip - w.wx_skip, c.wx_p885 - w.wx_p885, c.wx_every - w.wx_every,
                           c.wx_win - w.wx_win, c.wx_age - w.wx_age, c.wx_sample - w.wx_sample,
                           c.wx_untaken - w.wx_untaken, c.wx_stale_shown - w.wx_stale_shown,
                           c.wx_ui_read - w.wx_ui_read, c.wx_ui_stale - w.wx_ui_stale);
  // stale_shown's windowed class, its own block (wx0_judge.py's RE_WX ends at ui_read_stale): win = published 885
  // shows of a windowed frame whose T7 wrote 885 inside the eye windows only while its periphery was stale (included
  // in stale_shown). Printed with wx0[...] whenever WX0 is set or it moved.
  if (s.whole_cvar || c.wx_stale_win != w.wx_stale_win)
    wx_block += fmt::format(" wx0stale[win={}]", c.wx_stale_win - w.wx_stale_win);
  // (WX0 x O-S0, quest_n1::N1SampleTake; its own block after wx0[...] - wx0_judge.py's RE_WX ends at ui_read_stale)
  // held = due O-S0 samples that waited for a comparable frame, merged = due samples folded into a waiting one,
  // pending = one waits at the line. Printed while the oracle bit is latched with WX0, or when anything moved.
  if (((s.bits & quest_n1::kN1Oracle) && s.whole) || c.wx_os0_held != w.wx_os0_held ||
      c.wx_os0_merged != w.wx_os0_merged)
    wx_block += fmt::format(" os0gate[held={} merged={} pending={}]", c.wx_os0_held - w.wx_os0_held,
                            c.wx_os0_merged - w.wx_os0_merged, s.os0_gate.pending ? 1 : 0);
  // (GPU4 F2, quest/n1/n1_f2_walk_lite.h; its own block after the F2-E blocks so the older parsers keep their shape;
  // printed only while gta4_quest_n1_f2_lite is set or walk plans were timed in the window - with 0 the line is today's)
  // mode = the cvar now; walks = timed walk plans, us / max_us = their mean / longest time; lite / fb = frames whose
  // scans read the records / the commands (no accepted record frame); reads = commands read through the records'
  // fallback per lite frame; mode 2: cmp = frames compared, bad = frames with any differing answer (must be 0), by scan,
  // old_us / new_us = the three scans' mean time per compared frame on the commands / on the records
  // (GPU7 F2N; its own block after f2lite so the older parsers keep their shape; printed only when the window had a
  // walk plan with a stale 823 generation, i.e. after F2 elided a T1) frames = the defects (must be 0)
  if (c.f2_stale_checked != w.f2_stale_checked || c.f2_stale_unchecked != w.f2_stale_unchecked ||
      c.f2_stale_genchg != w.f2_stale_genchg)
    f2e_block += fmt::format(" f2stale[checked={} frames={} reads={} unchecked={} genchg={}]",
                             c.f2_stale_checked - w.f2_stale_checked, c.f2_stale_frames - w.f2_stale_frames,
                             c.f2_stale_reads - w.f2_stale_reads, c.f2_stale_unchecked - w.f2_stale_unchecked,
                             c.f2_stale_genchg - w.f2_stale_genchg);
  // (GPU7 F2N; its own block after f2stale) the stale marker's state at the
  // line: open=1 while an elided T1's generation waits for its next-frame check. Printed on every line of a window
  // with an elided T1 or a closed marker, and while one is open, so the last line of a process gives the judge the
  // exact end state (the balance t1_elided - closed must equal it, not "0 or 1").
  if (c.t1_elided != w.t1_elided || c.f2_stale_checked != w.f2_stale_checked ||
      c.f2_stale_unchecked != w.f2_stale_unchecked || c.f2_stale_genchg != w.f2_stale_genchg || s.f2_stale_gen)
    f2e_block += fmt::format(" f2open[open={}]", s.f2_stale_gen ? 1 : 0);
  if (const uint32_t lite_cv = (s.cxMode ? 1u : REXCVAR_GET(gta4_quest_n1_f2_lite)); lite_cv || c.f2lite_n != w.f2lite_n) {
    const uint64_t walks = c.f2lite_n - w.f2lite_n, lite = c.f2lite_frames - w.f2lite_frames;
    const uint64_t cmp = c.f2lite_cmp - w.f2lite_cmp;
    const auto per = [](uint64_t v, uint64_t n, double scale) { return n ? double(v) / double(n) / scale : 0.0; };
    f2e_block += fmt::format(
        " f2lite[mode={} walks={} us={:.1f} max_us={:.1f} lite={} fb={} reads={:.1f} cmp={} bad={} "
        "bad[t1,prev,after]={},{},{} old_us={:.1f} new_us={:.1f}]",
        lite_cv, walks, per(c.f2lite_ns - w.f2lite_ns, walks, 1000.0), double(s.f2lite_max_ns) / 1000.0, lite,
        c.f2lite_fb - w.f2lite_fb, per(c.f2lite_reads - w.f2lite_reads, lite, 1.0), cmp, c.f2lite_bad - w.f2lite_bad,
        c.f2lite_bad_t1 - w.f2lite_bad_t1, c.f2lite_bad_prev - w.f2lite_bad_prev,
        c.f2lite_bad_after - w.f2lite_bad_after, per(c.f2lite_old_ns - w.f2lite_old_ns, cmp, 1000.0),
        per(c.f2lite_new_ns - w.f2lite_new_ns, cmp, 1000.0));
  }
  // (F2C; at the line's very end, after wx0[...] and os0gate[...], so the older parsers keep their shape; printed while
  // F2 is latched or a counter moved in the window) mode = gta4_quest_n1_f2_taa latched; t4 = live F2 frames whose T4 TAA DIRECT staged
  // into P; band_p = F2-E band work drawn into P; fb = V's fail-closed fallbacks (P -> E, band into E; expected 0);
  // oracle_p = O-F2 samples whose live image (E vs B / A) was P; gate = live F2 frames TAA DIRECT's N1 gate refused
  std::string f2c_block;
  if ((s.bits & quest_n1::kN1F2) || c.f2c_t4 != w.f2c_t4 || c.f2c_fb != w.f2c_fb || c.f2c_gate != w.f2c_gate)
    f2c_block = fmt::format(" f2c[mode={} t4={} band_p={} fb={} oracle_p={} gate={} fb_off={}]", n1_f2_taa_ ? 1 : 0,
                            c.f2c_t4 - w.f2c_t4, c.f2c_band_p - w.f2c_band_p, c.f2c_fb - w.f2c_fb,
                            c.f2c_oracle_p - w.f2c_oracle_p, c.f2c_gate - w.f2c_gate, c.f2c_fb_off - w.f2c_fb_off);
  // The CXF2 line only under debug.gta4.cxf2 (latched now, or counted in this window): the players' line (no cxf2)
  // keeps its shape; under the Quest 3S profile (Q3S-PROF, quest_menu.h Quest3sProfile) on every N1Log.
#if REX_PLATFORM_ANDROID
  const bool cx_quest3s = ::quest_xr::menu::Quest3sProfile();
#else
  const bool cx_quest3s = false;
#endif
  if (s.cxMode || c.cxDenied != w.cxDenied || cx_quest3s ||
      c.cxModes[1] + c.cxModes[2] + c.cxModes[3] + c.cxModes[4] !=
          w.cxModes[1] + w.cxModes[2] + w.cxModes[3] + w.cxModes[4])
  NfgLog(fmt::format(
      "CXF2 m={} rows={},{},{},{},{} deny={} stage={} full={} nowin={} fb={} po={} direct={} open={} modebits={:#x} "
      "elide={} checked={} unchecked={} genchg={} reads={} lost={} fail={} drop={} after={} broken={} skip={} "
      "live={} tail={} lite={} bad={} stale={} miss={} trip={} ",
      s.cxMode,c.cxModes[0]-w.cxModes[0],c.cxModes[1]-w.cxModes[1],c.cxModes[2]-w.cxModes[2],
      c.cxModes[3]-w.cxModes[3],c.cxModes[4]-w.cxModes[4],c.cxDenied-w.cxDenied,c.cxStage-w.cxStage,
      c.cxFull-w.cxFull,c.cxNoWin-w.cxNoWin,c.cxFb-w.cxFb,c.cxPo-w.cxPo,c.cxDirect-w.cxDirect,
      s.f2_stale_gen?1:0,s.bits,c.t1_elided-w.t1_elided,
      c.f2_stale_checked-w.f2_stale_checked,c.f2_stale_unchecked-w.f2_stale_unchecked,
      c.f2_stale_genchg-w.f2_stale_genchg,c.f2_stale_reads-w.f2_stale_reads,c.f2_lost-w.f2_lost,
      c.f2_pipe_failed-w.f2_pipe_failed+c.t1_failed-w.t1_failed,c.f2_unreached-w.f2_unreached+c.f2e_unreached-w.f2e_unreached,
      c.f2e_fov.v_taa_after-w.f2e_fov.v_taa_after,c.f2e_broken-w.f2e_broken,c.f2_skips-w.f2_skips,
      c.take_f2-w.take_f2,c.take_tail-w.take_tail,c.f2lite_frames-w.f2lite_frames,c.f2lite_bad-w.f2lite_bad,
      c.f2_stale_frames-w.f2_stale_frames,c.f2_edge_untaped-w.f2_edge_untaped,uint32_t(s.tripped)));
  NfgLog(fmt::format(
      "n1 bits={:#x} ({}) cvar={:#x} s={:.1f} f={} refused[{}] take[s0,tail,f2]={},{},{} presents={} refuse[{}] whole={} "
      "dual={} dither_off={} e_written={} e_created={} e_released={} e_bytes={} debt={} late={} late_refuse={} "
      "debt_lost={} flash_refused={} t1_elided={} warm_queued=0 {} {}{}{} copies={} busy={} census[frames={},tail[{}],f2[{}],"
      "unsourced=warm|xrw,f2_t1={},lazy823={}/{}] oracle[os0:{} n={} pass={} fail={} vacuous={} "
      "invalid={} max={} d1share={:.4f} up={} rules={} fail[max,exact,down,share]={},{},{},{}] controls[{}] "
      "samples[oracle,c1,c2,c3,c4]={},{},{},{},{} variant={} trip={} gpu_ms={:.2f}/{:.2f} n={}{}",
      s.bits, quest_n1::N1BitsText(s.bits), s.cvar, seconds, c.frames - w.frames, refused.empty() ? "-" : refused,
      c.take_s0 - w.take_s0, c.take_tail - w.take_tail, c.take_f2 - w.take_f2, c.presents - w.presents,
      reasons(c.refuse, w.refuse), c.whole - w.whole, c.dual - w.dual, c.dither_off - w.dither_off,
      c.e_written - w.e_written, c.e_created, s.e_released, ui::vulkan::VulkanPresenter::EyeCompanionBytes(),
      c.debt - w.debt, c.late - w.late, arm_sum, c.debt_lost - w.debt_lost, c.flash_refused - w.flash_refused,
      c.t1_elided - w.t1_elided, tail_block, f2_block, f2k_block, f2e_block, xd(quest_n1::kXwCopies),
      xd(quest_n1::kXwBusy), c.dry_frames - w.dry_frames, reasons(c.dry_tail, w.dry_tail),
      reasons(c.dry_f2, w.dry_f2), c.f2_src - w.f2_src, c.lazy823_frames - w.lazy823_frames, c.lazy823 - w.lazy823,
      quest_n1::kN1VerdictNames[win.Window()],
      win.v[0] + win.v[1] + win.v[2] + win.v[3], win.v[quest_n1::kVdPass], win.v[quest_n1::kVdFail],
      win.v[quest_n1::kVdVacuous], win.v[quest_n1::kVdInvalid], xr[quest_n1::kXwMax],
      os_n ? double(os_d1) / double(os_n) : 0.0, up_text, rules_text, xd(quest_n1::kXwWhy),
      xd(quest_n1::kXwWhy + 1u), xd(quest_n1::kXwWhy + 2u), xd(quest_n1::kXwWhy + 3u), controls,
      c.samples[1] - w.samples[1], c.samples[2] - w.samples[2], c.samples[3] - w.samples[3],
      c.samples[4] - w.samples[4], c.samples[5] - w.samples[5], s.variant, c.trips - w.trips,
      gpu_n ? (c.gpu_sum - w.gpu_sum) / double(gpu_n) : 0.0, s.gpu_max, gpu_n, wx_block + f2c_block));
  s.last_logged = s.bits;
  N1WindowReset();
}

void Gta4NativeGraphicsSystem::N1Release() {
  N1F2Release();  // (the HdrTap modules, O-F2's scratch; quest/n1/n1_f2.inc)
  n1_bits_ = 0;
  n1_frame_ = N1Frame{};
  n1_resolve_src_ = nullptr;
  if (!n1_) return;
  N1State& s = *n1_;
  if (s.device)
    for (VkPipeline& p : s.pipes)
      if (p) {
        s.device->functions().vkDestroyPipeline(s.device->device(), p, nullptr);
        p = VK_NULL_HANDLE;
      }
  n1_.reset();
}
