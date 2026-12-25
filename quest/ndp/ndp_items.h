// Track C C-0 slice 1 (as built): the std-only types of the frame ITEM ARRAY -- the gta4_quest_ndp bits, the item frame
// and its swap / append / check rules (the worker appends one kCmd item per retained command in SwapAssemblyFrame
// order; the recorder checks item i <-> command i <-> NdCmdLite record i), the memo / override declarations C-1 will
// use, the frame-mode table, the GTA4NDP line and its verdict. No renderer type, no include outside std and the
// std-only quest headers: included at global scope by graphics_system.cpp (next to ndp_types.h) and by the host test
// quest/ndp/tests/ndp_items_tests.cpp (bash quest/ndp/tests/run_ndp_tests.sh). The renderer glue is
// quest/ndp/ndp_items.inc.
//
// SLICE 1 SCOPE. Only kCmd items exist: item index = command index = NdCmdLite index, proven on every frame the bit is
// latched (CheckItems). No native item, no NdpDraw is built here, no consumer reads the items, nothing the recorder
// records changes (gta4_quest_ndp 0: the code before the slice outside its [c0] marks, c0_off_check.py).
//
// SLICE 2 (bit 1024): the shadow NdpDraw table rides on the items as a SIDE TABLE (ShadowFrame, a member of
// ItemFrame: swapped and cleared with it), still no kDraw item; its rules are at the end of this file, its glue is
// quest/ndp/ndp_items_shadow.inc. Still nothing the recorder records changes.
//
// C-0 STEP 3 SLICE R2: the frame-mode table completed (15 rows, each with its action and a latch probe; the H2 rule as
// ModeTableOk, static_asserted), the probes as one pure rule over their inputs (ModeProbeRows; the glue only reads
// cvars / recorder state into ModeProbeIn), the latch's hold rows (ModeLatchStep) and the recorder's end-of-frame
// bracket (ModeEndStep: ndp_mode_late over every re-read row, which the host harness counts against its own record of
// the latch-time state and of the recorder's true decisions) and the "c0 modes" line. Census
// only: no row refuses anything before C-1. The base code paths (the recorder check's mode block, ItemsLine) are the
// base's, so they compile to the base's code (c0_pgo_check --mode obj).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

#include "ndp_types.h"
#include "../lane/lane_types.h"

namespace quest_ndp {

// ---- gta4_quest_ndp bits (slice 1: bit 1; slice 2: 256 / 512 / 1024 -- their own bits, so bit 1 keeps
// its slice-1 meaning and results: a deviation, which put the shadow into bit 1) ----
enum : uint32_t {
  kNdpBitItems = 1,     // C-0: the frame item array + its census (log only, GTA4NDP)
  kNdpBitCheck = 256,   // C-0 slice 2: check frames of the shadow table (every gta4_quest_ndp_n-th shadow frame)
  kNdpBitNc = 512,      // C-0 slice 2: negative controls on check frames (gta4_quest_ndp_nc mask; never in fps runs)
  kNdpBitShadow = 1024, // C-0 slice 2: the shadow NdpDraw table re-hosted on the item array (implies bit 1)
  kNdpBitsKnown = kNdpBitItems | kNdpBitCheck | kNdpBitNc | kNdpBitShadow,
};

// ---- the item word (ndp_types.h NdpItem: kind:4 | index:28, 4 B -- a deviation 's 8 B noted) ----
static_assert(NdpItem::kIndexMask >= (1u << 20) - 1, "C-0: an item index covers >= 1M items per frame");
static_assert(NdpItem::Make(kItemCmd, 5).kind() == kItemCmd && NdpItem::Make(kItemCmd, 5).index() == 5);

// ---- memos (C-0 step 1). NdpMatMemo is quest/ndp/ndp.inc's (LaneMemo<LaneMatKey, NdpMat, 4096>); the core /
// pipeline memo of C-1 (step 3, a P4b-style memo with full-key compare) is declared here and unused in C-0. ----
using NdpCoreMemo = quest_lane::LaneMemo<quest_lane::LaneCoreKey, quest_lane::LaneCoreFacts, 1024>;

// ---- NdpOverride: the side table of the planners that EDIT commands, keyed by item, applied by the C-4
// NdpRecordDraw. Declared only: in C-0..C-3 these classes stay old-path (the plan_role gate expands them). ----
enum OverrideKind : uint8_t {
  kOvFogOwnBindings,  // nd_fog.inc own_bindings
  kOvR4Ps41,          // R4 / ps41 edit (nd_r4.inc)
  kOvR3Cow,           // R3 chain copy-on-write (nd_r3_chain.inc)
  kOvBcrRename,       // BCR renames (nd_bcr.inc)
  kOvBloomOff,        // bloom-off (nd_bloom_off.inc)
  kOvNfgSkipDraw,     // NFG kActSkipDraw
  kOvCount
};
inline constexpr std::array<const char*, kOvCount> kOvNames{"fog_own", "r4_ps41", "r3_cow", "bcr", "bloom_off",
                                                            "nfg_skip"};
struct NdpOverride {
  uint32_t item = 0;  // the item index it applies to
  uint8_t kind = 0;   // OverrideKind
  uint8_t pad[3] = {};
  uint32_t a = 0, b = 0;  // kind-specific payload
};
static_assert(sizeof(NdpOverride) == 16 && std::is_trivially_copyable_v<NdpOverride> &&
              std::is_standard_layout_v<NdpOverride>);
static_assert(offsetof(NdpOverride, kind) == 4 && offsetof(NdpOverride, a) == 8 && offsetof(NdpOverride, b) == 12);

// ---- the frame-mode table (item 9). A row is a frame mode the native path must either refuse at the
// worker latch (the whole frame expanded), implement natively, refuse through the previous latch (prev-latch: a
// recorder-side mode whose probe the worker latch reads -- item 9 "moved to the previous frame's latch"), or keep open
// (no rule yet). Slice 1 is census only: frames counted per row.
// C-0 step 3 slice R2 (Part A item 3; as built) completes the table: 15 rows after kModeTlock (lprobe .. c), each with
// its action and a latch probe; still census only (nothing refuses anything before C-1). C-1's gate 1 takes every
// refuse row AND every prev-latch row: prev-latch is item 9's refusal of a recorder-side
// mode (Q3: oracle sample frames refused; diagnostics and traces refused), never a native path. ----
enum ModeSide : uint8_t {
  kSideW,       // worker-visible (a cvar / member the worker latch reads)
  kSideR,       // read by the recorder (the worker can read the cvar, but the recorder decides per frame)
  kSideWAtomic, // a worker-visible atomic set by another thread
  kSideWCmd,    // per command (the worker sees it at the append)
  kSideNone,    // implemented natively: nothing to latch
};
enum ModeAct : uint8_t {
  kActRefuse,     // C-1: refused at the worker latch (old path for the whole frame)
  kActNative,     // C-1: implemented on native items
  kActPrevLatch,  // C-1: a recorder-side mode refused through the latch (item 9): its probe runs at the worker latch
                  // (the previous latch, as the recorder sees it), the worker expands a frame latched with it, and the
                  // recorder follows the latched word (never turns the mode on for a frame latched without it). Late
                  // (on at the recorder, not latched) is a must-zero from C-1
  kActOpen,       // no rule yet (must be decided before its class goes live)
  kActRestOld,    // the rest of the frame goes the old way (kLfTlock)
};
enum ModeProbe : uint8_t {
  kProbeCvar,    // read at the latch (and, for kSideR, again by the recorder: mode_late)
  kProbeAtomic,  // an atomic read at the latch
  kProbeCmd,     // set by the append from the command
  kProbeFrame,   // a frame property (non-pipelined: the latch refuses it; TextureLock: an unclosed frame)
  kProbeNone,    // not probed in slice 1 (counted 0)
  kProbeGlobal,  // R2: a worker global read at the latch (gta4_quest_c's live latch of the frame)
};
enum ModeRow : uint8_t {
  kModeLean,     // gta4_quest_lean_stats (quest_lean_worker_mode_)
  kModeE4,       // gta4_quest_e4
  kModeP5,       // gta4_quest_p5
  kModeM46,      // gta4_quest_m46
  kModeCensus,   // gta4_quest_nd_census / gta4_quest_nd_stats
  kModeProfile,  // GPU profile capture (g_native_profile_capture_requested)
  kModeAttr,     // gta4_native_debug_gpu_attribution
  kModeTrace,    // fire / bulb / phone / TV traces (per command)
  kModeDrop,     // gta4_quest_debug_drop_shader / gta4_quest_debug_index_cap
  kModeGcull,    // gta4_quest_nd_gcull
  kModeR3Old,    // R3 old_path (a recorder plan decision; must be published one frame ahead)
  kModeOracle,   // O-G / O-D5 / fog-oracle sample frames (gta4_quest_nd_og_oracle / _nd_d5_oracle / _nd_fog_oracle)
  kModeFront,    // frontbuffer debt
  kModeEye,      // whole-eye 1/32, NFG / N1 / N2 / N5
  kModeNoPipe,   // not pipelined (gta4 worker records itself)
  kModeTlock,    // TextureLock partial frame
  // ---- R2: the rows R2  ----
  kModeLprobe,   // gta4_native_light_color_delta_probe != off (PrepareRoomLightProbes "room", the scene-write control)
  kModeCrumbs,   // gta4_native_gpu_breadcrumbs (end_rendering's per-scope marks)
  kModeNprobe,   // kNativeProbes diagnostics: diagnostic_frame (NativeTrace / NativeProbes / NativeTranslucency), render capture
  kModeWtrace,   // the water / cloud / water-HUD / final-draw traces (kNativeProbes + gta4_trace_*_frames)
  kModeE9,       // gta4_quest_nd_run_probe (E9: G runs drawn as their head; members not recorded, NOT exact)
  kModeShtp,     // gta4_quest_nd_sh_probe (the shadow-tail probe)
  kModeShst,     // gta4_quest_shadow_stats (the recorder's shadow tile census, a registry query every 16 frames)
  kModeOr,       // O-R: gta4_quest_nd_runs_or, or lean bit 1 off (A-full facts want the bytes on every frame)
  kModeRf,       // O-RF: gta4_quest_refl_oracle
  kModeSh,       // O-SH: gta4_quest_sh_oracle (its B side reads Scr)
  kModeLaud,     // gta4_quest_lean_audit (the producer's stamps, O1 / O7 at ClearNativeFrameCommands)
  kModeGmem,     // gta4_quest_nd_gmem / gta4_quest_nd_gmem_oracle (R9 GMEM topology, O-GM)
  kModeM30sh,    // the shadow probe (gta4_quest_sh_sort / _sh_scissor_probe / _sh_rec_time + its atlas state)
  kModeBloomO,   // the bloom-off oracle (gta4_quest_bloom_off_oracle)
  kModeC,        // gta4_quest_c live joins (C-1 LIVE atlas / G: NdpWorkerPresent's latch of this assembly frame)
  kModeCount
};
inline constexpr uint32_t kModeR2First = kModeLprobe;  // the rows R2 added; the rows are [0, kModeR2First)
struct ModeInfo {
  const char* name;  // line key (<= 6 chars)
  const char* what;  // the cvar / source
  ModeSide side;
  ModeAct act;
  ModeProbe probe;
};
inline constexpr std::array<ModeInfo, kModeCount> kModes{{
    {"lean", "gta4_quest_lean_stats", kSideW, kActRefuse, kProbeCvar},
    {"e4", "gta4_quest_e4", kSideW, kActRefuse, kProbeCvar},
    {"p5", "gta4_quest_p5", kSideW, kActRefuse, kProbeCvar},
    {"m46", "gta4_quest_m46", kSideW, kActRefuse, kProbeCvar},
    {"census", "gta4_quest_nd_census|gta4_quest_nd_stats", kSideR, kActPrevLatch, kProbeCvar},
    {"prof", "g_native_profile_capture_requested", kSideWAtomic, kActRefuse, kProbeAtomic},
    {"attr", "gta4_native_debug_gpu_attribution", kSideR, kActPrevLatch, kProbeCvar},
    {"trace", "fire|bulb|phone|tv trace (per command)", kSideWCmd, kActRefuse, kProbeCmd},
    {"drop", "gta4_quest_debug_drop_shader|gta4_quest_debug_index_cap", kSideR, kActPrevLatch, kProbeCvar},
    {"gcull", "gta4_quest_nd_gcull", kSideR, kActPrevLatch, kProbeCvar},
    {"r3old", "R3 old_path (recorder plan decision)", kSideR, kActOpen, kProbeNone},
    {"orac", "gta4_quest_nd_og_oracle|_nd_d5_oracle|_nd_fog_oracle", kSideR, kActPrevLatch, kProbeCvar},
    {"front", "frontbuffer debt", kSideR, kActOpen, kProbeNone},
    {"eye", "whole-eye 1/32, NFG/N1/N2/N5", kSideNone, kActNative, kProbeNone},
    {"nopipe", "!pipelined_recording_", kSideW, kActRefuse, kProbeFrame},
    {"tlock", "TextureLock partial frame", kSideW, kActRestOld, kProbeFrame},
    // R2. Every row has a latch probe (Q4: a recorder-side mode moves its probe to the previous latch); the recorder
    // re-reads the kSideR ones (mode_late). Every recorder-side row is prev-latch (the H2 side rule), i.e. refused
    // through the latch in C-1: the diagnostics and traces (item 9), the oracles' sample frames (Q3), e9 (as
    // gta4_quest_c's kGfE9), laud (Q5) and shst (Q10). c is the one worker row: census-only refuse (nothing changes at
    // ndp 0).
    {"lprobe", "gta4_native_light_color_delta_probe!=off", kSideR, kActPrevLatch, kProbeCvar},
    {"crumbs", "gta4_native_gpu_breadcrumbs", kSideR, kActPrevLatch, kProbeCvar},
    {"nprobe", "diag NativeTrace|NativeProbes|NativeTranslucency (diagnostic_frame, render capture)", kSideR,
     kActPrevLatch, kProbeCvar},
    {"wtrace", "NativeProbes+gta4_trace_cloud|water|water_hud|water_reflection_frames", kSideR, kActPrevLatch,
     kProbeCvar},
    {"e9", "gta4_quest_nd_run_probe", kSideR, kActPrevLatch, kProbeCvar},
    {"shtp", "gta4_quest_nd_sh_probe", kSideR, kActPrevLatch, kProbeCvar},
    {"shst", "gta4_quest_shadow_stats (held: the recorder's tiles_on lags it)", kSideR, kActPrevLatch, kProbeCvar},
    {"or", "gta4_quest_nd_runs_or|lean bit 1 off", kSideR, kActPrevLatch, kProbeCvar},
    {"rf", "gta4_quest_refl_oracle", kSideR, kActPrevLatch, kProbeCvar},
    {"sh", "gta4_quest_sh_oracle", kSideR, kActPrevLatch, kProbeCvar},
    {"laud", "gta4_quest_lean_audit (held: the producer latches it ahead)", kSideR, kActPrevLatch, kProbeCvar},
    {"gmem", "gta4_quest_nd_gmem|gta4_quest_nd_gmem_oracle", kSideR, kActPrevLatch, kProbeCvar},
    {"m30sh", "gta4_quest_sh_sort|_sh_scissor_probe|_sh_rec_time|M30 atlas state", kSideR, kActPrevLatch, kProbeCvar},
    {"bloomo", "gta4_quest_bloom_off_oracle", kSideR, kActPrevLatch, kProbeCvar},
    {"c", "gta4_quest_c live joins (g_ndp_live)", kSideW, kActRefuse, kProbeGlobal},
}};
constexpr uint32_t ModeBit(ModeRow r) { return 1u << r; }
static_assert(kModeCount <= 32, "the frame's mode word holds every row");
// The recorder-side rows the recorder re-reads per frame (mode_late: on at the recorder, not seen by the latch).
template <size_t N>
constexpr uint32_t ModeRecorderMaskOf(const std::array<ModeInfo, N>& t) {
  uint32_t m = 0;
  for (uint32_t r = 0; r < N; ++r)
    if (t[r].side == kSideR && t[r].probe == kProbeCvar) m |= 1u << r;
  return m;
}
constexpr uint32_t ModeRecorderMask() { return ModeRecorderMaskOf(kModes); }
// (R2) the base rows: the recorder check's own mode block (NdpItemsRecorderCheck, the base's code since slice
// 1: the re-read at PrepareFrameTextures, the items line's ndp_mode_late) uses exactly the base's value, in the base's
// own form -- the same loop over the same 16 rows as the base's ModeRecorderMask(), so the check's IR (and with it its
// PGO CFG hash and its code) is the base's: c0_pgo_check gen / obj. ModeEndStep re-reads every row at the frame's end.
constexpr uint32_t ModeRecorderMask28() {
  uint32_t m = 0;
  for (uint32_t r = 0; r < kModeR2First; ++r)
    if (kModes[r].side == kSideR && kModes[r].probe == kProbeCvar) m |= 1u << r;
  return m;
}
static_assert(ModeRecorderMask28() == (ModeRecorderMask() & ((1u << kModeR2First) - 1u)));
// R2: the rows the worker latch probes (a cvar / global / atomic read when a new assembly latches). The latch's mode
// word is exactly these rows (+ trace from the append); every kSideR row with a cvar probe is among them (Q4).
template <size_t N>
constexpr uint32_t ModeLatchMaskOf(const std::array<ModeInfo, N>& t) {
  uint32_t m = 0;
  for (uint32_t r = 0; r < N; ++r)
    if (t[r].probe == kProbeCvar || t[r].probe == kProbeAtomic || t[r].probe == kProbeGlobal) m |= 1u << r;
  return m;
}
constexpr uint32_t ModeLatchMask() { return ModeLatchMaskOf(kModes); }
// The H2 rule: a row's action fits its side (a recorder-only row is never refused AT the worker latch: it is refused
// through the previous latch -- which needs its latch probe -- or is open; a worker row is refused or ends the frame's
// native part; a native row has no side; a global probe is the worker's own).
constexpr bool ModeRowOk(const ModeInfo& m) {
  if (m.probe == kProbeGlobal && m.side != kSideW) return false;
  switch (m.side) {
    case kSideR: return m.act == kActOpen || (m.act == kActPrevLatch && m.probe == kProbeCvar);
    case kSideW: case kSideWAtomic: case kSideWCmd: return m.act == kActRefuse || m.act == kActRestOld;
    case kSideNone: return m.act == kActNative;
  }
  return false;
}
// R2 the whole table (H2; a static_assert below and the host test's mutated copies): every row ok, names unique,
// non-empty and <= 6 characters (the line keys), and every R2 row probed at the latch (a cvar, or the worker's global).
constexpr bool ModeNameEq(const char* a, const char* b) {
  for (; *a && *a == *b; ++a, ++b) {
  }
  return *a == *b;
}
template <size_t N>
constexpr bool ModeTableOk(const std::array<ModeInfo, N>& t) {
  if (N > 32) return false;
  for (size_t r = 0; r < N; ++r) {
    if (!ModeRowOk(t[r]) || !t[r].name || !t[r].what || !*t[r].name || !*t[r].what) return false;
    size_t len = 0;
    while (t[r].name[len]) ++len;
    if (len > 6) return false;
    for (size_t q = 0; q < r; ++q)
      if (ModeNameEq(t[q].name, t[r].name)) return false;
    if (r >= kModeR2First && t[r].probe != kProbeCvar && t[r].probe != kProbeGlobal) return false;
  }
  return true;
}
static_assert(ModeTableOk(kModes), "the frame-mode table breaks the H2 rule");
static_assert((ModeRecorderMask() & ~ModeLatchMask()) == 0, "every re-read row is probed at the latch (Q4)");

// ---- R2: the probes of R2's recorder-side rows as ONE pure rule over their inputs. The glue only fills
// ModeProbeIn (quest/ndp/ndp_items.inc NdpItemsModeFill, at the latch and at the recorder's frame end); run_ndp_tests.sh
// pins every field to its source, and the host test drives each field alone (H2 probes: each sets exactly its rows).
// Each row is the recorder's own gate or a superset of it; rows whose recorder state outlives the cvar read that state
// (m30_state) or are held (shst, laud: ModeHoldStep).
struct ModeProbeIn {
  uint32_t lprobe = 0;            // gta4_native_light_color_delta_probe != "off" (the latch: the recorder's published copy)
  uint32_t crumbs = 0;            // gta4_native_gpu_breadcrumbs
  uint32_t diag_probes = 0;       // CachedDiagnosticsEnabled(kNativeProbes)
  uint32_t diag_trace = 0;        // CachedDiagnosticsEnabled(kNativeTrace)
  uint32_t diag_transl = 0;       // CachedDiagnosticsEnabled(kNativeTranslucency)
  uint32_t trace_startup = 0;     // gta4_trace_startup_content
  uint32_t trace_native = 0;      // gta4_trace_native_renderer
  uint32_t trace_cloud = 0;       // gta4_trace_cloud_frames
  uint32_t trace_water = 0;       // gta4_trace_water_frames
  uint32_t trace_water_hud = 0;   // gta4_trace_water_hud_frames
  uint32_t trace_water_refl = 0;  // gta4_trace_water_reflection_frames
  uint32_t run_probe = 0;         // gta4_quest_nd_run_probe
  uint32_t sh_probe_known = 0;    // gta4_quest_nd_sh_probe & kNdShtProbeKnown
  uint32_t shadow_stats = 0;      // gta4_quest_shadow_stats (a registry query: NdpItemsShadowStatsQuery)
  uint32_t nd_runs = 0;           // gta4_quest_nd_runs
  uint32_t runs_or = 0;           // gta4_quest_nd_runs_or
  uint32_t runs_lean_or = 0;      // gta4_quest_nd_runs_lean & kNdAfLeanOr
  uint32_t refl_oracle = 0;       // gta4_quest_refl_oracle
  uint32_t sh_oracle = 0;         // gta4_quest_sh_oracle
  uint32_t lean_audit = 0;        // gta4_quest_lean_audit
  uint32_t nd_gmem = 0;           // gta4_quest_nd_gmem
  uint32_t gmem_oracle = 0;       // gta4_quest_nd_gmem_oracle
  uint32_t sh_sort = 0;           // gta4_quest_sh_sort
  uint32_t sh_scissor = 0;        // gta4_quest_sh_scissor_probe
  uint32_t sh_rec_time = 0;       // gta4_quest_sh_rec_time
  uint32_t m30_state = 0;         // The carried state: g_m30sh.any || g_m30sh_loop || g_m30sh_force (an atlas still
                                  // tracked or a forced redraw pending: M30ShFrame runs on, whatever the cvars)
  uint32_t bloom_oracle = 0;      // gta4_quest_bloom_off_oracle
};
inline constexpr uint32_t kModeProbeFields = 27;  // (the H2 probe test drives each one alone)
static_assert(sizeof(ModeProbeIn) == kModeProbeFields * sizeof(uint32_t), "every ModeProbeIn field is a uint32_t");
constexpr uint32_t ModeProbeRows(const ModeProbeIn& in) {
  uint32_t m = 0;
  if (in.lprobe) m |= ModeBit(kModeLprobe);
  if (in.crumbs) m |= ModeBit(kModeCrumbs);
  // (ShouldCaptureDiagnosticFrame / ShouldProbeContentFrame / render_capture_armed: kNativeProbes arms them all; trace
  // or translucency arm diagnostic_frame with a trace cvar)
  if (in.diag_probes || ((in.diag_trace || in.diag_transl) && (in.trace_startup || in.trace_native)))
    m |= ModeBit(kModeNprobe);
  if (in.diag_probes && (in.trace_cloud || in.trace_water || in.trace_water_hud || in.trace_water_refl))
    m |= ModeBit(kModeWtrace);
  if (in.run_probe) m |= ModeBit(kModeE9);
  if (in.sh_probe_known) m |= ModeBit(kModeShtp);
  if (in.shadow_stats) m |= ModeBit(kModeShst);
  // (nd_af_runs.inc NdAfRunsLatch: want_bytes = !lean_or || or_frame on an A-full frame)
  if (in.nd_runs && (in.runs_or || !(in.runs_lean_or && in.nd_runs >= 2))) m |= ModeBit(kModeOr);
  if (in.refl_oracle) m |= ModeBit(kModeRf);
  if (in.sh_oracle) m |= ModeBit(kModeSh);
  if (in.lean_audit) m |= ModeBit(kModeLaud);
  if (in.nd_gmem || in.gmem_oracle) m |= ModeBit(kModeGmem);
  if (in.sh_sort || in.sh_scissor || in.sh_rec_time || in.m30_state) m |= ModeBit(kModeM30sh);
  if (in.bloom_oracle) m |= ModeBit(kModeBloomO);
  return m;
}
// Rows whose recorder state outlives the cvar are HELD: a row seen on stays on for `len` more steps (len 0: no hold).
// The latch: shst 24 latches (the recorder's tiles_on queries the registry 1 in kModeShstQueryEvery = 16 recorded frames
// and stays on <= 15 frames after its last query; the recorder runs <= 2 frames behind the latch), laud 8 latches (the
// producer latches gta4_quest_lean_audit at its own frame begin, at most kQuestLeanRingSegments = 8 lean frames ahead).
// The recorder's end: shst 17 frames (tiles_on stays on <= 15 recorded frames after a query saw the cvar on). Both sides
// query gta4_quest_shadow_stats on every call (the latch per latch, the end per ended frame: only while bit 1 latches).
inline constexpr uint32_t kModeShstQueryEvery = 16;
inline constexpr uint16_t kModeHoldShstLatch = 24, kModeHoldLaudLatch = 8, kModeHoldShstEnd = 17;
struct ModeHold {
  uint16_t shst_len = 0, laud_len = 0;  // the hold lengths (steps)
  uint16_t shst = 0, laud = 0;          // steps left
};
inline uint32_t ModeHoldStep(ModeHold& h, uint32_t rows) {
  const auto one = [&rows](uint16_t& left, ModeRow r, uint16_t len) {
    if (rows & ModeBit(r)) {
      left = len;
    } else if (left) {
      --left;
      rows |= ModeBit(r);
    }
  };
  one(h.shst, kModeShst, h.shst_len);
  one(h.laud, kModeLaud, h.laud_len);
  return rows;
}
// The latch (glue NdpItemsModeR2Latch, from NdpItemSwap's mode lambda; harness Swap): `base` = the rows the latch read
// (NdpItemsModeAtLatch | NdpItemsModeRecorderRows, the base's), `r2` = ModeProbeRows of the latch's inputs | c. Returns
// the latched word (holds applied) and keeps it as the START read of the frame the recorder takes at this swap (the
// latch runs at the swap that hands the recorder its frame, while the recorder is idle).
struct ModeLatchState {
  ModeHold hold{kModeHoldShstLatch, kModeHoldLaudLatch};
  uint32_t start = 0;      // the last latched word (holds applied)
  uint32_t start_seq = 0;  // latches so far
};
inline uint32_t ModeLatchStep(ModeLatchState& s, uint32_t base, uint32_t r2) {
  const uint32_t word = ModeHoldStep(s.hold, base | r2);
  s.start = word;
  ++s.start_seq;
  return word;
}
// The recorder's frame end (glue NdpItemsModeEnd, from NdpItemClear: ClearNativeFrameCommands right after O7, before
// the items go; harness Record), once per checked frame: `latched` = the frame's latched word (ItemFrame::mode), `end` =
// the rows re-read now (the rows' cvars | ModeProbeRows of the end's inputs, the state included). The recorder's
// decisions of the frame fall between the swap that handed it the frame (that swap's latch read: START) and this end,
// so the frame's recorder rows are rec = hold(start | end) & ModeRecorderMask(), and late = rec & ~latched. Only a cvar
// turned on and off again strictly inside one recording escapes the bracket ("Limits"). Without a latch since the
// previous end (the bit went off for the next frame) the start is the previous end.
struct ModesWindow {
  uint32_t bits = 0;           // the last ended frame's gta4_quest_ndp word
  uint64_t chk = 0, late = 0;  // checked frames ended; frames with a late row (ndp_mode_late over every re-read row)
  std::array<uint64_t, kModeCount> rows{};       // frames per row: latched, or in the recorder's bracket
  std::array<uint64_t, kModeCount> late_rows{};  // frames per re-read row on in the bracket but not latched
  uint64_t t0 = 0;             // window start (ns)
};
struct ModeEndState {
  ModeHold hold{kModeHoldShstEnd, 0};
  uint32_t prev_end = 0;  // the previous end's rows
  uint32_t seen_seq = 0;  // ModeLatchState::start_seq at the previous end
  bool use_start = true;  // (harness control only: the bracket without its start read)
};
inline uint32_t ModeEndStep(ModesWindow& m, ModeEndState& e, const ModeLatchState& l, uint32_t latched, uint32_t end) {
  const uint32_t start = !e.use_start ? 0u : l.start_seq != e.seen_seq ? l.start : e.prev_end;
  e.seen_seq = l.start_seq;
  e.prev_end = end;
  const uint32_t rec = ModeHoldStep(e.hold, start | end) & ModeRecorderMask();
  const uint32_t late = rec & ~latched;
  ++m.chk;
  if (late) ++m.late;
  const uint32_t all = latched | rec;
  for (uint32_t k = 0; k < kModeCount; ++k) {
    if (all >> k & 1u) ++m.rows[k];
    if (late >> k & 1u) ++m.late_rows[k];
  }
  return late;
}

// ---- C-0 slice 2: the shadow NdpDraw table of a frame -- a SIDE TABLE next to the items, not kDraw items (a
// kDraw item would break "item index = command index = NdCmdLite index": in C-0 every would-be native is still
// expanded and retained, so it already is a kCmd item). Entry j: draws[j] (the NdpDraw built from the record before its
// expansion), item[j] (the kCmd item index of that expansion, strictly increasing; kShdPend until it is retained) and,
// on check frames, facts[j]. In C-1 entry j becomes item Make(kItemDraw, j): this table is the kDraw index space.
inline constexpr uint32_t kShdPend = UINT32_MAX;
inline constexpr size_t kShdReserve = 2048;
// The controls of bit 512 (gta4_quest_ndp_nc, a mask; 1 of 64 attached entries per class on a check frame, the next
// enabled kind that applies, rotated per class).
enum ShdNc : uint8_t {
  kShdNcRing,   // 1: vs_off += 256 on the stored draw (the output wiring): must trip fbad[vs_off] at the recorder
  kShdNcStart,  // 2: the draw rebuilt with args[2] + 3 through FillFromRecord (the input path): must trip fbad[args]
  kShdNcSlip,   // 4: attached to pos - 1 when that keeps the order (the association): must trip shd_id
  kShdNcLite,   // 8: RT0's write mask ^ 0xF in the record-made NdLiteFacts (judged at the worker): must trip lite_bad
  kShdNcCount
};
inline constexpr std::array<const char*, kShdNcCount> kShdNcNames{"ring", "start", "slip", "lite"};
inline constexpr uint32_t kShdNcMaskAll = (1u << kShdNcCount) - 1;
// An entry's identity: the expansion's quest_lean_record (lean_builder.inc: frame << 32 | record + 1).
constexpr uint64_t ShadowDrawId(const NdpDraw& d) { return uint64_t(d.lean_frame) << 32 | (uint64_t(d.record) + 1); }
struct ShadowCtl {
  uint32_t j = 0;    // the entry
  uint8_t kind = 0;  // ShdNc (ring / start / slip: judged by the recorder)
};
// The worker counters of one frame (summed into the recorder window at the frame's check, as the items' are).
struct ShadowCounts {
  uint64_t recs = 0;                       // lean records seen (each lands in adm[] or fail[] once)
  std::array<uint64_t, kClsCount> adm{};   // admitted (G = the SceneToGBuffer phase class; atlas incl. T1 VS+PS casters)
  uint64_t adm_ps = 0;                     // ... atlas casters with a PS (T1)
  std::array<uint64_t, kAdmCount> fail{};  // refused, by gate
  uint64_t vs_nosh = 0, mat_hit = 0, mat_miss = 0;
  uint64_t ent = 0;          // entries attached to their expansion's kCmd item
  uint64_t live = 0;         // pending entries whose record gta4_quest_c's live path joined (never expanded)
  uint64_t unatt = 0;        // pending entries never attached (a C1w drop or a failed expansion)
  uint64_t trace_skip = 0;   // entries dropped at the attach: the expansion carries a tv / phone / fire / bulb trace
  uint64_t reload_skip = 0;  // check-frame admissions without an entry: a latched cvar changed since the latch
  uint64_t timed = 0, adm_ns = 0, build_ns = 0, clk_ns = 0, ref_timed = 0, ref_ns = 0, warm_timed = 0, warm_ns = 0;
  // the 1-of-64 samples taken while gta4_quest_c is latched: its NdpWorkerPre read the same record's interns right
  // before, so the build runs warm -- kept apart (a lower bound, never the price; refusals not timed)
  uint64_t c_timed = 0, c_build_ns = 0;
  uint64_t x_chk = 0, x_skip = 0, adm_x = 0, build_x = 0, live_x = 0;  // the cross-check with gta4_quest_c
  uint64_t lite_chk = 0;
  std::array<uint64_t, kLCount> lite_bad{};
  std::array<uint64_t, kShdNcCount> nc_app{}, nc_trip{};  // (trip here: the lite kind's, judged at the worker)
  void Add(const ShadowCounts& o) {
    recs += o.recs;
    for (size_t i = 0; i < adm.size(); ++i) adm[i] += o.adm[i];
    adm_ps += o.adm_ps;
    for (size_t i = 0; i < fail.size(); ++i) fail[i] += o.fail[i];
    vs_nosh += o.vs_nosh;
    mat_hit += o.mat_hit;
    mat_miss += o.mat_miss;
    ent += o.ent;
    live += o.live;
    unatt += o.unatt;
    trace_skip += o.trace_skip;
    reload_skip += o.reload_skip;
    timed += o.timed;
    adm_ns += o.adm_ns;
    build_ns += o.build_ns;
    clk_ns += o.clk_ns;
    ref_timed += o.ref_timed;
    ref_ns += o.ref_ns;
    warm_timed += o.warm_timed;
    warm_ns += o.warm_ns;
    c_timed += o.c_timed;
    c_build_ns += o.c_build_ns;
    x_chk += o.x_chk;
    x_skip += o.x_skip;
    adm_x += o.adm_x;
    build_x += o.build_x;
    live_x += o.live_x;
    lite_chk += o.lite_chk;
    for (size_t i = 0; i < lite_bad.size(); ++i) lite_bad[i] += o.lite_bad[i];
    for (size_t i = 0; i < nc_app.size(); ++i) nc_app[i] += o.nc_app[i];
    for (size_t i = 0; i < nc_trip.size(); ++i) nc_trip[i] += o.nc_trip[i];
  }
};
struct ShadowFrame {
  bool on = false;       // latched with bit 1024 (with its item frame)
  bool chk = false;      // a check frame (bit 256): facts built, the recorder compares every entry
  bool mode_ok = false;  // no frame mode of ShadowRefuseMask() at the latch (gate 1)
  uint8_t cv = 0;        // the latched NdpCv (packed by the glue: NdpItemsCvPack)
  uint32_t nc = 0;       // the control mask (bit 512 on a check frame; 0 = none)
  std::vector<NdpDraw> draws;
  std::vector<uint32_t> item;   // item[j]: draws[j]'s kCmd item (kShdPend: not retained yet; only the last can be)
  std::vector<NdpFacts> facts;  // check frames: facts[j]
  std::vector<ShadowCtl> ctl;   // the frame's ring / start / slip control entries (in j order)
  uint64_t pend_id = 0;         // the pending entry's identity (ShadowDrawId)
  size_t pend_live_n = 0;       // gta4_quest_c's native list length at the pending entry's Pre
  ShadowCounts w;
  void Clear() {  // (capacity kept; a frame never latched with 1024 never allocated: capacity 0)
    on = chk = mode_ok = false;
    cv = 0;
    nc = 0;
    draws.clear();
    item.clear();
    facts.clear();
    ctl.clear();
    pend_id = 0;
    pend_live_n = 0;
    w = ShadowCounts{};
  }
};

// ---- the item frame (follows its command frame as NdLiteFrame does: nd_cmd_lite.h NdLiteSwapFrames) ----
struct ItemFrame {
  std::vector<NdpItem> items;  // items[i] = Make(kItemCmd, i) for the frame's retained command i (slice 1)
  uint32_t latch = 0;          // the gta4_quest_ndp word latched with the frame
  uint32_t mode = 0;           // ModeBit()s seen at the latch (+ kModeTrace by the append)
  bool on = false, closed = false, bad = false;
  bool lite_on = false;        // the NdCmdLite assembly frame was on at the same latch (its partner)
  uint64_t sig = 0;  // ItemSigStep fold of the appended commands' addresses, in order (the recorder refolds its array)
  uint32_t plan_frame = UINT32_MAX;  // the recorder's first check of this frame (restart guard, as NdLiteFrame's)
  // Worker counters of this frame (the recorder sums them at its check).
  uint32_t item_mis_w = 0, lite_mis_w = 0, idx_ovf = 0;
  uint64_t app_ns = 0, app_timed = 0;  // append cost, 1 of 64 timed
  ShadowFrame shd;  // C-0 slice 2 (bit 1024): the frame's shadow table (swapped and cleared with the items)
  void Clear() {
    items.clear();  // (capacity kept; an off frame never allocated: capacity 0)
    latch = mode = 0;
    on = closed = bad = lite_on = false;
    sig = 0;
    plan_frame = UINT32_MAX;
    item_mis_w = lite_mis_w = idx_ovf = 0;
    app_ns = app_timed = 0;
    shd.Clear();
  }
};

// SwapAssemblyFrame (worker, recorder idle), after current_frame_.swap(assembly_frame_) and the lite swap: the items
// follow their frame; a new, EMPTY assembly is cleared and latches (the recorder_sync restore swap keeps a partly
// assembled frame with its items).
inline void ItemSwapFrames(ItemFrame& assembly, ItemFrame& frame, bool assembly_empty, bool latch, uint32_t word,
                           uint32_t mode, bool lite_on) {
  std::swap(assembly, frame);
  if (assembly_empty) {
    assembly.Clear();
    assembly.on = latch;
    if (latch) {
      assembly.latch = word;
      assembly.mode = mode;
      assembly.lite_on = lite_on;
    }
  }
}
// The swap's off path: nothing to carry (both sides off) and no new assembly to latch.
inline bool ItemSwapSkip(bool assembly_empty, const ItemFrame& assembly, const ItemFrame& frame) {
  return !assembly_empty && !assembly.on && !frame.on;
}
// A new assembly latches with bit 1 under the pipelined recorder only (non-pipelined: counted nopipe).
inline bool ItemLatchOf(bool assembly_empty, uint32_t word, bool pipelined) {
  return assembly_empty && (word & kNdpBitItems) && pipelined;
}

// NdpItemSwap's whole rule (the glue and the host harness both run this): after the skip test, the gta4_quest_ndp word
// is read (word_of) only at a new assembly and the mode rows (mode_of) only at a latch; lite_on = the NdCmdLite
// assembly frame after its own swap. Returns true when bit 1 was seen at a new assembly but not latched (nopipe).
template <class WordOf, class ModeOf>
inline bool ItemSwapStep(ItemFrame& a, ItemFrame& f, bool assembly_empty, bool pipelined, bool lite_on, WordOf&& word_of,
                         ModeOf&& mode_of) {
  if (ItemSwapSkip(assembly_empty, a, f)) return false;
  uint32_t word = assembly_empty ? (uint32_t(word_of()) & kNdpBitsKnown) : 0u;
  if (word & kNdpBitShadow) word |= kNdpBitItems;  // (slice 2: the shadow table rides on the items)
  const bool latch = ItemLatchOf(assembly_empty, word, pipelined);
  const bool nopipe = (word & kNdpBitItems) && !latch;  // (word != 0 only at a new assembly)
  if (!latch && !a.on && !f.on) return nopipe;
  ItemSwapFrames(a, f, assembly_empty, latch, word, latch ? uint32_t(mode_of()) : 0u, lite_on);
  if (latch && a.items.capacity() < 4096) a.items.reserve(4096);
  return nopipe;
}

// The frame signature: an order-sensitive fold of the command addresses, one step per item. An index item names no
// command, so without it "item i = command i" was proven only by the counts on a frame latched without its NdCmdLite
// partner (lite_off); with it the recorder refolds its own array: a command array that is not the one the items were
// appended for, or is in another order, fails sig_mis whatever the lite frame does. (splitmix64's finalizer over h ^ p:
// a bijection per step, so two orders collide only by chance.)
inline uint64_t ItemSigStep(uint64_t h, const void* cmd) {
  uint64_t x = h ^ (uint64_t(reinterpret_cast<uintptr_t>(cmd)) + 0x9E3779B97F4A7C15ull);
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

// retain_assembled, pipelined branch (worker, `f.on`), after the command's NdCmdLite record and before
// assembly_frame_.push_back: `pos` = assembly_frame_.size() (the command's index), `lite` = the lite frame is on (its
// record of this command was appended: lite_recs / lite_ptrs = its sizes, lite_back = its last pointer).
inline void ItemAppendCmd(ItemFrame& f, size_t pos, bool lite, size_t lite_recs, size_t lite_ptrs,
                          const void* lite_back, const void* cmd) {
  if (pos != f.items.size()) [[unlikely]] {
    ++f.item_mis_w;
    f.bad = true;
  }
  if (pos > size_t(NdpItem::kIndexMask)) [[unlikely]] {
    ++f.idx_ovf;
    f.bad = true;
  }
  f.items.push_back(NdpItem::Make(kItemCmd, uint32_t(pos)));
  f.sig = ItemSigStep(f.sig, cmd);
  if (lite && (lite_recs != f.items.size() || lite_ptrs != f.items.size() || lite_back != cmd)) [[unlikely]] {
    ++f.lite_mis_w;
    f.bad = true;
  }
}
// NdpItemAppendCmd's rule (glue and harness): the lite partner latched with the items is the lite assembly frame now
// (lite_frame_on: g_nd_lite_wk.asm_frame.on; the two latch together, so they never differ), then the item.
inline void ItemAppendStep(ItemFrame& f, size_t pos, bool lite_frame_on, size_t lite_recs, size_t lite_ptrs,
                           const void* lite_back, const void* cmd) {
  if (lite_frame_on != f.lite_on) [[unlikely]] {
    ++f.lite_mis_w;
    f.bad = true;
  }
  ItemAppendCmd(f, pos, f.lite_on && lite_frame_on, lite_recs, lite_ptrs, lite_back, cmd);
}

// The recorder's must-zero check of one frame (also the host harness's): item i is kCmd i of `n_cmds` commands, and
// with `lite` the NdCmdLite record i names the command of item i (lite_at(i): its pointer, or null when recs[i].cmd and
// ptrs[i] differ); the frame signature is the fold of cmd_at(0..n) (sig_mis). cmd_at(i) is never null.
struct ItemCheck {
  uint32_t cnt_mis = 0, item_mis = 0, lite_mis = 0, idx_ovf = 0, sig_mis = 0;
  bool Ok() const { return !cnt_mis && !item_mis && !lite_mis && !idx_ovf && !sig_mis; }
};
template <class CmdAt, class LiteAt>
inline ItemCheck CheckItems(const ItemFrame& f, size_t n_cmds, CmdAt&& cmd_at, bool lite, size_t n_lite_recs,
                            size_t n_lite_ptrs, LiteAt&& lite_at) {
  ItemCheck r;
  const size_t n = f.items.size();
  if (n != n_cmds) r.cnt_mis = 1;
  if (n_cmds > size_t(NdpItem::kIndexMask) + 1) r.idx_ovf = 1;
  const size_t m = std::min(n, n_cmds);
  for (size_t i = 0; i < m; ++i)
    if (f.items[i].word != NdpItem::Make(kItemCmd, uint32_t(i)).word) ++r.item_mis;
  // the signature: the recorder's own array, refolded (a count mismatch is cnt_mis already)
  if (n == n_cmds) {
    uint64_t h = 0;
    for (size_t i = 0; i < n_cmds; ++i) h = ItemSigStep(h, cmd_at(i));
    if (h != f.sig) r.sig_mis = 1;
  }
  if (lite) {
    if (n_lite_recs != n || n_lite_ptrs != n) ++r.lite_mis;
    const size_t k = std::min(n, std::min(n_lite_recs, n_lite_ptrs));
    for (size_t i = 0; i < k; ++i) {
      const NdpItem it = f.items[i];
      if (it.kind() != kItemCmd || it.index() >= n_cmds) {
        ++r.lite_mis;
        continue;
      }
      const void* p = lite_at(i);
      if (!p || p != cmd_at(size_t(it.index()))) ++r.lite_mis;
    }
  }
  return r;
}

// The partners (recorder): the NdCmdLite frame on the recorder side is the one latched with this item frame -- on
// together, closed together (a swap that moved one without the other shows here: swap_bad).
inline bool ItemPartnerBad(const ItemFrame& f, bool lite_frame_on, bool lite_frame_closed) {
  return f.lite_on != lite_frame_on || (f.lite_on && f.closed != lite_frame_closed);
}

// ---- the recorder window and the GTA4NDP line (every ~5 s while frames are latched; < 1 KB) ----
struct ItemsWindow {
  uint32_t bits = 0;  // the last latched gta4_quest_ndp word
  uint64_t frames = 0;    // recorder PrepareFrameTextures visits of latched frames (restarts included)
  uint64_t chk = 0;       // frames checked (one per frame; frames - chk = plan restarts)
  uint64_t part = 0;      // checked frames not closed by a Present (the worker's TextureLock recording)
  uint64_t tmp = 0;       // checked frames whose walk is not the command array (temporal prefilters / no counts)
  uint64_t nopipe = 0;    // new assemblies with bit 1 not latched: not pipelined (the worker's count; 0 today:
                          // SwapAssemblyFrame runs only with the pipelined recorder, so a serial run logs no line)
  uint64_t lite_off = 0;  // checked frames latched without the NdCmdLite frame
  uint64_t unchk = 0;     // latched frames cleared without a check (informational: a device reset / shutdown drops its
                          // partial frame unrecorded; else a recorded frame whose PrepareFrameTextures never ran)
  // census (sums over checked frames)
  uint64_t items = 0, cmd = 0, draw = 0, res = 0, clr = 0, hof = 0, mrk = 0, oth = 0, car = 0, nat = 0;
  uint64_t app_ns = 0, app_timed = 0, chk_ns = 0;
  // must-zeros of slice 1 (worker and recorder sides summed)
  uint64_t item_mis = 0, lite_mis = 0, cnt_mis = 0, idx_ovf = 0, swap_bad = 0, sig_mis = 0;
  // must-zeros: 0 by construction in slice 1 (no native item exists); mode_late is informational until C-1
  uint64_t cmd_touch = 0, cmd_on_draw = 0, ringfb = 0, mode_late = 0, lost = 0, slot_late = 0, layout_bad = 0,
           skip = 0, cap_bad = 0, pin_miss = 0;
  // checked frames per row of the base table (nopipe: the worker's count). R2: R2's rows and the end bracket are
  // ModesWindow's -- this struct keeps its size, so the renderer's global layout (and with it the generated code of
  // every function that only addresses a neighbouring global) stays the base's: c0_pgo_check --mode obj.
  std::array<uint64_t, kModeR2First> modes{};
  uint64_t t0 = 0;  // window start (ns)
};

enum ItemsVerdict : uint8_t { kIvOff, kIvVacuous, kIvOk, kIvFail };
inline constexpr std::array<const char*, 4> kIvNames{"OFF", "VACUOUS", "ITEMS_OK", "ITEMS_FAIL"};
// The must-zeros that fail a window (every one but mode_late, which becomes a must-zero from C-1).
inline constexpr std::array<const char*, 15> kItemsMustZero{
    "item_mis",   "lite_mis", "cnt_mis",   "idx_ovf",    "swap_bad", "sig_mis", "ndp_cmd_touch", "ndp_cmd_on_draw",
    "ndp_ringfb", "lost",     "slot_late", "layout_bad", "skip",     "cap_bad", "pin_miss"};
inline std::array<uint64_t, 15> ItemsMustZeroValues(const ItemsWindow& w) {
  return {w.item_mis, w.lite_mis, w.cnt_mis,   w.idx_ovf,    w.swap_bad, w.sig_mis, w.cmd_touch, w.cmd_on_draw,
          w.ringfb,   w.lost,     w.slot_late, w.layout_bad, w.skip,     w.cap_bad, w.pin_miss};
}

// NdpItemClear's rule (glue and harness; ClearNativeFrameCommands, the frame side): the items go with their frame; a
// latched frame that was never checked is counted (unchk) -- the chk-vs-frames guard as a counter.
inline void ItemClearFrame(ItemFrame& f, ItemsWindow& w) {
  if (f.on && f.plan_frame == UINT32_MAX) ++w.unchk;
  f.Clear();
}

// NdpItemsRecorderCheck's must-zero part (glue and harness): one visit of a latched frame. Returns false on a plan
// restart (counted in frames only); else the frame is checked once and `mode` is its latch rows (+ tlock when
// unclosed). lite_*: the recorder-side NdCmdLite frame (g_nd_lite_frm); cmd_at(i): the address of command i.
template <class CmdAt, class LiteAt>
inline bool ItemsCheckFrame(ItemsWindow& w, ItemFrame& f, uint32_t submitted_frame, size_t n_cmds, CmdAt&& cmd_at,
                            bool lite_frame_on, bool lite_frame_closed, size_t lite_recs, size_t lite_ptrs,
                            LiteAt&& lite_at, uint32_t& mode) {
  ++w.frames;
  if (f.plan_frame == submitted_frame) return false;
  f.plan_frame = submitted_frame;  // (the recorder owns the frame side: a plan restart checks once)
  ++w.chk;
  w.bits = f.latch;
  mode = f.mode;
  if (!f.closed) {
    ++w.part;
    mode |= ModeBit(kModeTlock);
  }
  if (!f.lite_on) ++w.lite_off;
  if (ItemPartnerBad(f, lite_frame_on, lite_frame_closed)) ++w.swap_bad;
  const ItemCheck r = CheckItems(f, n_cmds, cmd_at, f.lite_on && lite_frame_on, lite_recs, lite_ptrs, lite_at);
  w.cnt_mis += r.cnt_mis;
  w.item_mis += r.item_mis + f.item_mis_w;
  w.lite_mis += r.lite_mis + f.lite_mis_w;
  w.idx_ovf += r.idx_ovf + f.idx_ovf;
  w.sig_mis += r.sig_mis;
  w.app_ns += f.app_ns;
  w.app_timed += f.app_timed;
  w.items += f.items.size();
  w.cmd += n_cmds;
  return true;
}
inline ItemsVerdict ItemsVerdictOf(const ItemsWindow& w) {
  if (!w.frames && !w.nopipe) return kIvOff;
  for (const uint64_t v : ItemsMustZeroValues(w))
    if (v) return kIvFail;
  if (!w.chk) return kIvVacuous;
  return kIvOk;
}
// NdpItemsRecorderCheck's mode block (the base's lines, kept inline in the glue so the recorder check compiles to the
// base's code; the harness runs this copy and run_ndp_tests.sh pins the glue's lines to it): `latched` = the frame's
// latched word, `mode` = latched (+ tlock), `rec` = NdpItemsModeRecorderRows() at PrepareFrameTextures. Late over the
// re-read rows (the items line's ndp_mode_late); the rows' census. R2's rows: ModeEndStep at the frame end.
inline void ItemsModeStep28(ItemsWindow& w, uint32_t latched, uint32_t mode, uint32_t rec) {
  if (rec & ~latched & ModeRecorderMask28()) ++w.mode_late;
  mode |= rec;
  for (uint32_t k = 0; k < kModeR2First; ++k)
    if (mode >> k & 1u) ++w.modes[k];
}
inline std::string ItemsLine(const ItemsWindow& w) {
  const double c = w.chk ? double(w.chk) : 1.0;
  char buf[1280];
  const auto pf = [&](uint64_t v) { return double(v) / c; };
  std::string modes;
  for (uint32_t r = 0; r < kModeR2First; ++r)
    if (w.modes[r]) {
      char m[48];
      std::snprintf(m, sizeof(m), "%s%s:%llu", modes.empty() ? "" : ",", kModes[r].name,
                    (unsigned long long)w.modes[r]);
      modes += m;
    }
  if (modes.empty()) modes = "-";
  const auto u = [](uint64_t v) { return (unsigned long long)v; };
  std::snprintf(buf, sizeof(buf),
                "c0 items b=%u frames=%llu chk=%llu part=%llu tmp=%llu nopipe=%llu lite_off=%llu unchk=%llu items_pf=%.1f "
                "cmd_pf=%.1f draw_pf=%.1f res_pf=%.1f clr_pf=%.1f hof_pf=%.1f mrk_pf=%.1f oth_pf=%.1f car_pf=%.1f "
                "nat_pf=%.1f app_ns=%.1f chk_us=%.1f item_mis=%llu lite_mis=%llu cnt_mis=%llu idx_ovf=%llu "
                "swap_bad=%llu sig_mis=%llu ndp_cmd_touch=%llu ndp_cmd_on_draw=%llu ndp_ringfb=%llu ndp_mode_late=%llu lost=%llu "
                "slot_late=%llu layout_bad=%llu skip=%llu cap_bad=%llu pin_miss=%llu modes=%s verdict=%s",
                w.bits, u(w.frames), u(w.chk), u(w.part), u(w.tmp), u(w.nopipe), u(w.lite_off), u(w.unchk), pf(w.items),
                pf(w.cmd), pf(w.draw), pf(w.res), pf(w.clr), pf(w.hof), pf(w.mrk), pf(w.oth), pf(w.car), pf(w.nat),
                w.app_timed ? double(w.app_ns) / double(w.app_timed) : 0.0,
                w.chk ? double(w.chk_ns) / 1000.0 / double(w.chk) : 0.0, u(w.item_mis), u(w.lite_mis),
                u(w.cnt_mis), u(w.idx_ovf), u(w.swap_bad), u(w.sig_mis), u(w.cmd_touch), u(w.cmd_on_draw), u(w.ringfb),
                u(w.mode_late), u(w.lost), u(w.slot_late), u(w.layout_bad), u(w.skip), u(w.cap_bad), u(w.pin_miss),
                modes.c_str(), kIvNames[ItemsVerdictOf(w)]);
  return buf;
}
// R2: the frame-mode census line of the recorder's end bracket (its own window, every ~5 s while latched frames
// end, and once when gta4_quest_ndp bit 1 reads off; < 1 KB):
//   c0 modes b= chk= late= rows=<row:frames,..|-> late_rows=<row:frames,..|->
// chk: checked frames ended; late: frames with a late row (ndp_mode_late over EVERY re-read row, the ones included
// -- the items line's ndp_mode_late is the rows at PrepareFrameTextures only); rows: frames per row, latched or in
// the bracket; late_rows: frames per re-read row on in the bracket but not latched.
inline std::string ModesLine(const ModesWindow& mw) {
  const auto list = [](const std::array<uint64_t, kModeCount>& a) {
    std::string s;
    for (uint32_t r = 0; r < kModeCount; ++r)
      if (const uint64_t v = a[r]) {
        char m[48];
        std::snprintf(m, sizeof(m), "%s%s:%llu", s.empty() ? "" : ",", kModes[r].name, (unsigned long long)v);
        s += m;
      }
    return s.empty() ? std::string("-") : s;
  };
  char buf[1280];
  std::snprintf(buf, sizeof(buf), "c0 modes b=%u chk=%llu late=%llu rows=%s late_rows=%s", mw.bits,
                (unsigned long long)mw.chk, (unsigned long long)mw.late, list(mw.rows).c_str(),
                list(mw.late_rows).c_str());
  return buf;
}


// ================================================================ C-0 slice 2: the shadow table's rules --
// The glue (quest/ndp/ndp_items_shadow.inc) and the host harness (quest/ndp/tests/ndp_items_tests.cpp H9..H12) run these
// same functions; the glue only reads the renderer's state into them (run_ndp_tests.sh pins both sides).

// Gate 1's frame modes: the worker-latched rows the native path refuses (kActRefuse with a latch probe: lean, e4, p5,
// m46, prof -- trace is per command, the trace_skip of the attach; nopipe never latches). R2: the rows only -- the
// shadow's gate 1 and its comparability with gta4_quest_c's frame modes (ShadowComparable) stay slice 2's; R2's rows
// are census only until C-1's gate 1 takes the whole table (every refuse and prev-latch row).
constexpr uint32_t ShadowRefuseMask() {
  uint32_t m = 0;
  for (uint32_t r = 0; r < kModeR2First; ++r)
    if (kModes[r].act == kActRefuse && (kModes[r].side == kSideW || kModes[r].side == kSideWAtomic) &&
        (kModes[r].probe == kProbeCvar || kModes[r].probe == kProbeAtomic))
      m |= 1u << r;
  return m;
}

// The cross-check with gta4_quest_c's own admission of the same record (NdpWorkerPre ran right before; read only): the
// two are computed under the same rules only when c latched the class and the same class definition, the same frame
// modes and the same cvar latch. `fail` / `cls` / `vs_only`: ours (cls = kClsCount: refused without a class); c_bits =
// c's latched word. Records refused before the class gate are comparable (c refuses them too: its gate 3b only refuses
// more); a record refused at the class gate is not under LiveGOn (c's target-set G class may admit it).
inline bool ShadowComparable(uint32_t c_bits, bool c_frame_ok, bool mode_ok, bool cv_eq, uint8_t fail, uint8_t cls,
                             bool vs_only) {
  if (!c_bits || !cv_eq || c_frame_ok != mode_ok) return false;
  if (fail == kAdmFrame || fail == kAdmRec || fail == kAdmPre || fail == kAdmMat) return true;
  const uint32_t cb = ClassBitsOf(c_bits);
  if (cls == kClsAtlas)
    return (cb & kBitAtlas) && (vs_only || (c_bits & (kBitLive | kBitLiveTex)) == (kBitLive | kBitLiveTex));
  if (cls == kClsG) return (cb & kBitG) && !LiveGOn(c_bits);
  return !LiveGOn(c_bits);
}

// The per-class control rotation and the warm-sample tick: persistent across frames (glue: one global; harness: its own).
struct ShadowRot {
  std::array<uint64_t, kClsCount> seen{};
  std::array<uint32_t, kClsCount> rr{};
  uint64_t warm = 0;
};

// NdpItemSwap, right after ItemSwapStep: a new, empty assembly latched with bit 1024 opens its shadow frame -- the check
// flag (bit 256: every CheckPeriod(n)-th shadow frame), the control mask (bit 512, check frames only), gate 1's frame
// modes, the table's reserve (2 048 entries at the first latch; 0 while never latched). n_of / nc_of are read only when
// their bit is latched. Returns true when it latched (the glue then packs the cvar latch into shd.cv).
template <class NOf, class NcOf>
inline bool ShadowLatchStep(ItemFrame& a, bool assembly_empty, uint64_t& shd_frames, NOf&& n_of, NcOf&& nc_of) {
  if (!assembly_empty || !a.on || !(a.latch & kNdpBitShadow)) return false;
  ShadowFrame& s = a.shd;  // (cleared by the latch's ItemFrame::Clear)
  s.on = true;
  s.mode_ok = !(a.mode & ShadowRefuseMask());
  ++shd_frames;
  s.chk = (a.latch & kNdpBitCheck) && CheckFrame(shd_frames, CheckPeriod(uint32_t(n_of())));
  s.nc = (s.chk && (a.latch & kNdpBitNc)) ? (uint32_t(nc_of()) & kShdNcMaskAll) : 0u;
  if (s.draws.capacity() < kShdReserve) {
    s.draws.reserve(kShdReserve);
    s.item.reserve(kShdReserve);
  }
  if (s.chk && s.facts.capacity() < kShdReserve) s.facts.reserve(kShdReserve);
  return true;
}

inline bool ShadowPending(const ShadowFrame& s) { return !s.item.empty() && s.item.back() == kShdPend; }
inline void ShadowPop(ShadowFrame& s) {
  s.draws.pop_back();
  s.item.pop_back();
  if (s.facts.size() > s.item.size()) s.facts.pop_back();
}
// live_of(draw, live_n) of a pending entry: kShdNotLive (c's native list did not grow by this record), kShdLiveSame
// (it did: c joined the record live, never expanded; its native compared equal or was not comparable), kShdLiveDiff.
enum ShdLive : uint8_t { kShdNotLive, kShdLiveSame, kShdLiveDiff };
// A pending entry is resolved: at the next lean record's Pre, at the worker Present (NdpItemsWorkerClose) and at a swap
// of an unclosed assembly (a recorder_sync / shutdown), so a kShdPend never reaches the recorder.
template <class LiveOf>
inline void ShadowDropPending(ShadowFrame& s, LiveOf&& live_of) {
  if (!ShadowPending(s)) return;
  const uint8_t l = uint8_t(live_of(static_cast<const NdpDraw&>(s.draws.back()), s.pend_live_n));
  if (l == kShdNotLive) {
    ++s.w.unatt;
  } else {
    ++s.w.live;
    if (l == kShdLiveDiff) ++s.w.live_x;
  }
  ShadowPop(s);
}
// NdpItemSwap's part (before the swap): an unclosed assembly's pending entry (a Present's was resolved by its close).
template <class LiveOf>
inline void ShadowSwapDrop(ItemFrame& a, LiveOf&& live_of) {
  if (a.shd.on && !a.closed) ShadowDropPending(a.shd, live_of);
}
// The Present's part (NdpItemsWorkerClose).
template <class LiveOf>
inline void ShadowCloseDrop(ItemFrame& a, LiveOf&& live_of) {
  if (a.shd.on) ShadowDropPending(a.shd, live_of);
}
// NdpItemsWorkerClose's body (the Present, worker): the pending entry resolved, then the frame closed.
template <class LiveOf>
inline void ItemCloseStep(ItemFrame& a, LiveOf&& live_of) {
  ShadowCloseDrop(a, live_of);
  a.closed = true;
}
// The admission's result (NdpItemAdmit, glue): kAdmOk or the refusing gate; the class once gate 5 found one (kClsCount
// before); VS-only material; the material facts (an NdpMat of the shadow's own memo).
struct ShadowAdm {
  uint8_t fail = kAdmOk;
  uint8_t cls = kClsCount;
  bool vs_only = false;
  const void* mat = nullptr;
};
// The first step of a lean record's Pre.
template <class LiveOf>
inline void ShadowPreBegin(ShadowFrame& s, LiveOf&& live_of) {
  ++s.w.recs;
  ShadowDropPending(s, live_of);
}
// An admitted record: counted; on a check frame whose latched cvars changed (reload) no entry is opened; else the
// entry is opened pending (its draw stored: C-1 writes the same slot). Returns true when it was opened.
inline bool ShadowAdmit(ShadowFrame& s, const NdpDraw& d, size_t live_n, bool reload) {
  ++s.w.adm[d.cls < kClsCount ? d.cls : 0];
  if (reload) {
    ++s.w.reload_skip;
    return false;
  }
  s.draws.push_back(d);
  s.item.push_back(kShdPend);
  s.pend_id = ShadowDrawId(d);
  s.pend_live_n = live_n;
  return true;
}
// Check frames: the opened entry's facts (the glue builds them right after ShadowAdmit).
inline void ShadowAdmitFacts(ShadowFrame& s, const NdpFacts& f) { s.facts.push_back(f); }

// NdpItemAppendCmd, after ItemAppendStep (`pos` = the command's item index): the pending entry attaches to the
// retained DIP that carries its identity; anything else (a live carrier retained between the Pre and the expansion, an
// old-path command) leaves it pending. A traced expansion drops it (the per-command refuse row). Check frames: the
// record-made NdLiteFacts against the command's (lite_of(kShdLitePlain)); controls. Outside check frames 1 of 64
// attached entries is a warm sample (the glue rebuilds it into a scratch, timed).
enum ShdLiteQ : uint8_t { kShdLitePlain, kShdLiteReach, kShdLiteTrip };
struct ShadowAttach {
  bool attached = false, warm = false;
  uint32_t j = 0;
};
template <class LiteOf, class RebuildStart>
inline ShadowAttach ShadowAttachStep(ShadowFrame& s, ShadowRot& rot, size_t pos, bool dip, uint64_t lean_record,
                                     bool trace, LiteOf&& lite_of, RebuildStart&& rebuild_start) {
  ShadowAttach r;
  if (!ShadowPending(s) || !dip || lean_record != s.pend_id) return r;
  if (trace) {
    ++s.w.trace_skip;
    ShadowPop(s);
    return r;
  }
  const uint32_t j = uint32_t(s.item.size() - 1);
  s.item[j] = uint32_t(pos);
  ++s.w.ent;
  r.attached = true;
  r.j = j;
  if (!s.chk) {
    r.warm = (rot.warm++ & 63u) == 0;
    return r;
  }
  ++s.w.lite_chk;
  const uint32_t ld = uint32_t(lite_of(kShdLitePlain));
  for (uint32_t k = 0; k < kLCount; ++k)
    if (ld >> k & 1u) ++s.w.lite_bad[k];
  if (!s.nc) return r;
  const uint8_t cls = s.draws[j].cls < kClsCount ? s.draws[j].cls : 0;
  if (!NcPick(rot.seen[cls]++)) return r;
  for (uint32_t i = 0; i < kShdNcCount; ++i) {
    const uint32_t k = (rot.rr[cls] + i) % kShdNcCount;
    if (!(s.nc >> k & 1u)) continue;
    bool applied = false;
    switch (k) {
      case kShdNcRing:
        s.draws[j].vs_off += 256;
        applied = true;
        break;
      case kShdNcStart:
        rebuild_start(s.draws[j]);
        applied = true;
        break;
      case kShdNcSlip:
        if (pos >= 1 && (j == 0 || uint64_t(pos - 1) > uint64_t(s.item[j - 1]))) {
          s.item[j] = uint32_t(pos - 1);
          applied = true;
        }
        break;
      default:  // kShdNcLite: on an entry whose lite compared equal, when the perturbation reaches the record-made facts
        if (ld == 0 && lite_of(kShdLiteReach) != 0) {
          applied = true;
          if (lite_of(kShdLiteTrip) != 0) ++s.w.nc_trip[kShdNcLite];
        }
        break;
    }
    if (!applied) continue;
    ++s.w.nc_app[k];
    if (k != kShdNcLite) s.ctl.push_back({j, uint8_t(k)});
    rot.rr[cls] = k + 1;
    break;
  }
  return r;
}

// ---- the recorder window and the c0 shadow line (from the same flush as the items line; < 1.625 KB) ----
struct ShadowWindow {
  uint32_t bits = 0, nc = 0;  // the last latched word; the control masks seen (OR)
  uint64_t frames = 0;        // checked shadow frames
  uint64_t chk_fr = 0;        // ... of them check frames
  ShadowCounts c;             // the worker counters of those frames
  uint64_t tbl_max = 0;       // the largest table (capacity, bytes)
  uint64_t shd_chk = 0, shd_chk_ns = 0;  // entries compared (controls excluded); the compare's cost
  std::array<uint64_t, kClsCount> chk_cls{};  // ... of them per class (the oracle's >= 30 per class)
  // must-zeros (with Sum(c.lite_bad), c.adm_x, c.build_x, c.live_x)
  uint64_t shd_ord = 0, shd_cnt = 0, shd_id = 0, shd_bad = 0;
  std::array<uint64_t, kFCount> fbad{};
  std::array<uint64_t, kShdNcCount> nc_trip{};  // the recorder's trips (ring / start / slip)
};
enum ShadowVerdict : uint8_t { kSvOff, kSvPrice, kSvVacuous, kSvFail, kSvOk, kSvControlOk, kSvInvalid };
inline constexpr std::array<const char*, 7> kSvNames{"OFF", "PRICE", "VACUOUS", "SHADOW_FAIL", "SHADOW_OK",
                                                     "CONTROL_OK", "INVALID"};
inline constexpr std::array<const char*, 8> kShadowMustZero{"shd_ord", "shd_cnt", "shd_id", "shd_bad",
                                                            "lite_bad",  "adm_x",   "build_x", "live_x"};
inline std::array<uint64_t, 8> ShadowMustZeroValues(const ShadowWindow& w) {
  uint64_t lb = 0;
  for (uint64_t v : w.c.lite_bad) lb += v;
  return {w.shd_ord, w.shd_cnt, w.shd_id, w.shd_bad, lb, w.c.adm_x, w.c.build_x, w.c.live_x};
}
// The control trips of a window: the worker's (lite) and the recorder's (ring / start / slip).
inline uint64_t ShadowTrip(const ShadowWindow& w, uint32_t k) { return w.c.nc_trip[k] + w.nc_trip[k]; }
// OFF (no shadow frame), SHADOW_FAIL (a must-zero), PRICE (1024 without 256: nothing compared), with 512 CONTROL_OK
// (some control applied and every applied one tripped every time) else INVALID (an untripped control invalidates;
// nothing applied), VACUOUS (256 and nothing compared), SHADOW_OK. A failure is never VACUOUS / PRICE / CONTROL_OK.
// An enabled kind with no application in a window does not invalidate it (slip applies only where the item indices
// leave a gap); that every enabled kind was applied is judged over the lap (sum of nc_app per kind > 0).
inline ShadowVerdict ShadowVerdictOf(const ShadowWindow& w) {
  if (!w.frames) return kSvOff;
  for (uint64_t v : ShadowMustZeroValues(w))
    if (v) return kSvFail;
  if (!(w.bits & kNdpBitCheck)) return kSvPrice;
  if (w.bits & kNdpBitNc) {
    if (!w.nc) return kSvInvalid;
    uint64_t app = 0;
    for (uint32_t k = 0; k < kShdNcCount; ++k) {
      if (!(w.nc >> k & 1u)) continue;
      if (ShadowTrip(w, k) != w.c.nc_app[k]) return kSvInvalid;
      app += w.c.nc_app[k];
    }
    return app ? kSvControlOk : kSvInvalid;
  }
  if (!w.shd_chk) return kSvVacuous;
  return kSvOk;
}

// NdpItemsRecorderCheck, after ItemsCheckFrame returned true (once per frame, before any planner edits a command):
// every frame the order / count must-zeros; on check frames each entry against the command the recorder will record at
// its item -- id_at(i): command i's quest_lean_record when it is a DIP, else 0; exp_at(i): NdpFromExpansion of command
// i (a DIP); bad(j, item, diff, native, expansion): a mismatch (diff = 0: the identity). Returns true on a check frame.
template <class IdAt, class ExpAt, class Bad>
inline bool ShadowCheckFrame(ShadowWindow& w, const ItemFrame& f, size_t n_cmds, IdAt&& id_at, ExpAt&& exp_at,
                             Bad&& bad) {
  const ShadowFrame& s = f.shd;
  if (!s.on) return false;
  ++w.frames;
  w.bits = f.latch;
  w.nc |= s.nc;
  w.c.Add(s.w);
  const uint64_t tbl = uint64_t(s.draws.capacity()) * sizeof(NdpDraw) + uint64_t(s.item.capacity()) * 4u +
                       uint64_t(s.facts.capacity()) * sizeof(NdpFacts);
  w.tbl_max = std::max(w.tbl_max, tbl);
  const size_t n = s.draws.size();
  if (s.item.size() != n || (s.chk && s.facts.size() != n) || uint64_t(n) != s.w.ent || s.ctl.size() > n) ++w.shd_cnt;
  const size_t m = std::min(n, s.item.size());
  for (size_t j = 0; j < m; ++j) {
    const uint32_t it = s.item[j];
    if (it == kShdPend || size_t(it) >= n_cmds || (j && it <= s.item[j - 1])) ++w.shd_ord;
  }
  if (!s.chk) return false;
  ++w.chk_fr;
  const size_t k = std::min(m, s.facts.size());
  size_t c = 0;  // the next control entry (s.ctl is in j order)
  for (size_t j = 0; j < k; ++j) {
    uint8_t kind = kShdNcCount;
    while (c < s.ctl.size() && s.ctl[c].j < j) ++c;
    if (c < s.ctl.size() && s.ctl[c].j == j) kind = s.ctl[c].kind;
    const uint32_t it = s.item[j];
    if (it == kShdPend || size_t(it) >= n_cmds) continue;  // (shd_ord)
    NdpCheck a;
    a.d = s.draws[j];
    a.f = s.facts[j];
    if (uint64_t(id_at(size_t(it))) != ShadowDrawId(a.d)) {
      if (kind == kShdNcSlip) {
        ++w.nc_trip[kShdNcSlip];
      } else {
        ++w.shd_id;
        bad(j, it, 0u, a, static_cast<const NdpCheck*>(nullptr));
      }
      continue;
    }
    if (kind == kShdNcSlip) continue;  // (an untripped slip)
    const NdpCheck b = exp_at(size_t(it));
    const uint32_t diff = Diff(a, b);
    if (kind == kShdNcRing || kind == kShdNcStart) {
      if (diff >> (kind == kShdNcRing ? kFVsOff : kFArgs) & 1u) ++w.nc_trip[kind];
      continue;
    }
    ++w.shd_chk;
    ++w.chk_cls[a.d.cls < kClsCount ? a.d.cls : 0];
    if (diff) {
      ++w.shd_bad;
      for (uint32_t b2 = 0; b2 < kFCount; ++b2)
        if (diff >> b2 & 1u) ++w.fbad[b2];
      bad(j, it, diff, a, &b);
    }
  }
  return true;
}

inline std::string ShadowLine(const ShadowWindow& w) {
  const ShadowCounts& c = w.c;
  const double fr = w.frames ? double(w.frames) : 1.0;
  char buf[2048];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = std::min(sizeof(buf) - 1, n + size_t(k));
  };
  const auto u = [](uint64_t v) { return (unsigned long long)v; };
  const auto pf = [&](uint64_t v) { return double(v) / fr; };
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  const auto arr = [&](const auto& a) {
    for (size_t i = 0; i < a.size(); ++i) put("%s%llu", i ? "," : "", u(a[i]));
  };
  put("c0 shadow b=%u frames=%llu chk_fr=%llu rec_pf=%.1f adm_pf[g,atlas]=%.1f,%.1f adm_ps_pf=%.1f ent_pf=%.1f "
      "live_pf=%.1f unatt_pf=%.1f trace_skip=%llu adm_fail[",
      w.bits, u(w.frames), u(w.chk_fr), pf(c.recs), pf(c.adm[kClsG]), pf(c.adm[kClsAtlas]), pf(c.adm_ps), pf(c.ent),
      pf(c.live), pf(c.unatt), u(c.trace_skip));
  for (size_t i = 1; i < kAdmCount; ++i) put("%s%s", i > 1 ? "," : "", kAdmNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kAdmCount; ++i) put("%s%.1f", i > 1 ? "," : "", pf(c.fail[i]));
  put(" vs_nosh_pf=%.1f mat=%llu/%llu adm_ns=%.0f build_ns=%.0f ref_ns=%.0f clk_ns=%.0f timed=%llu ref_timed=%llu "
      "warm_ns=%.0f warm_timed=%llu c_build_ns=%.0f c_timed=%llu tbl_kb=%.0f shd_chk=%llu chk_cls[g,atlas]=%llu,%llu "
      "shd_chk_us=%.1f reload_skip=%llu x_chk=%llu x_skip=%llu "
      "adm_x=%llu build_x=%llu live_x=%llu shd_ord=%llu shd_cnt=%llu shd_id=%llu shd_bad=%llu fbad[",
      pf(c.vs_nosh), u(c.mat_hit), u(c.mat_miss), avg(c.adm_ns, c.timed), avg(c.build_ns, c.timed),
      avg(c.ref_ns, c.ref_timed), avg(c.clk_ns, c.timed), u(c.timed), u(c.ref_timed), avg(c.warm_ns, c.warm_timed),
      u(c.warm_timed), avg(c.c_build_ns, c.c_timed), u(c.c_timed), double(w.tbl_max) / 1024.0, u(w.shd_chk),
      u(w.chk_cls[kClsG]), u(w.chk_cls[kClsAtlas]),
      w.chk_fr ? double(w.shd_chk_ns) / 1000.0 / double(w.chk_fr) : 0.0, u(c.reload_skip), u(c.x_chk), u(c.x_skip),
      u(c.adm_x), u(c.build_x), u(c.live_x), u(w.shd_ord), u(w.shd_cnt), u(w.shd_id), u(w.shd_bad));
  for (size_t i = 0; i < kFCount; ++i) put("%s%s", i ? "," : "", kFieldNames[i]);
  put("%s", "]=");
  arr(w.fbad);
  put(" lite_chk=%llu lite_bad[", u(c.lite_chk));
  for (size_t i = 0; i < kLCount; ++i) put("%s%s", i ? "," : "", kLiteNames[i]);
  put("%s", "]=");
  arr(c.lite_bad);
  put(" nc=%u nc_app[", w.nc);
  for (size_t i = 0; i < kShdNcCount; ++i) put("%s%s", i ? "," : "", kShdNcNames[i]);
  put("%s", "]=");
  arr(c.nc_app);
  put("%s", " nc_trip=");
  for (uint32_t k = 0; k < kShdNcCount; ++k) put("%s%llu", k ? "," : "", u(ShadowTrip(w, k)));
  put(" verdict=%s", kSvNames[ShadowVerdictOf(w)]);
  return std::string(buf, n);
}

}  // namespace quest_ndp
